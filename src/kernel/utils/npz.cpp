#include "utils/npz.h"

#include "utils/platform.h"
#include "utils/validation.h"

#include <ATen/ATen.h>
#include <zip.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <sstream>
#include <stdexcept>

namespace morphopt
{
    void save_npz(const std::filesystem::path &p_path, const Arrays &p_arrays,
                  const std::map<std::string, std::vector<std::string>> &p_labels)
    {
        auto tmp = p_path;
        tmp += ".tmp";
        const auto filename = detail::utf8(tmp);
        std::vector<std::string> files;
        files.reserve(p_arrays.size() + p_labels.size());
        std::unique_ptr<zip_t, decltype(&zip_discard)> archive(
            zip_open(filename.c_str(), ZIP_CREATE | ZIP_TRUNCATE, nullptr), zip_discard);
        detail::require(bool(archive), "Cannot create " + filename);
        auto store =
            [&](const std::string &name, const std::string &type, at::IntArrayRef shape, const void *data, size_t bytes)
        {
            std::string header = "{'descr': '" + type + "', 'fortran_order': False, 'shape': (";
            for (auto n : shape)
            {
                header += std::to_string(n) + ", ";
            }
            header += "), }";
            header.append(63 - (10 + header.size()) % 64, ' ');
            header += '\n';
            auto &file = files.emplace_back("\x93NUMPY\x01\x00", 8);
            file.push_back(char(header.size() & 255));
            file.push_back(char(header.size() >> 8));
            file += header;
            if (bytes)
            {
                file.append(static_cast<const char *>(data), bytes);
            }
            auto *source = zip_source_buffer(archive.get(), file.data(), file.size(), 0);
            detail::require(source != nullptr, "Cannot create NPZ source");
            if (zip_file_add(archive.get(), (name + ".npy").c_str(), source, 0) < 0)
            {
                zip_source_free(source);
                throw std::runtime_error("Cannot write " + name);
            }
        };
        for (const auto &[name, array] : p_arrays)
        {
            auto value = array.cpu().contiguous();
            const auto type = value.scalar_type();
            detail::require(type == at::kDouble || type == at::kHalf || type == at::kLong || type == at::kInt ||
                                type == at::kBool,
                            "Unsupported checkpoint type");
            store(name,
                  type == at::kDouble ? "<f8"
                  : type == at::kHalf ? "<f2"
                  : type == at::kBool ? "|b1"
                  : type == at::kInt  ? "<i4"
                                      : "<i8",
                  value.sizes(), value.const_data_ptr(), value.nbytes());
        }
        for (const auto &[name, labels] : p_labels)
        {
            size_t width = 1;
            for (const auto &label : labels)
            {
                width = std::max(width, label.size());
            }
            std::vector<char32_t> data(width * labels.size());
            for (size_t i = 0; i < labels.size(); ++i)
            {
                std::copy(labels[i].begin(), labels[i].end(), data.begin() + width * i);
            }
            store(name, "<U" + std::to_string(width), {static_cast<int64_t>(labels.size())}, data.data(),
                  data.size() * sizeof(char32_t));
        }
        detail::require(zip_close(archive.get()) == 0, "Cannot finish " + filename);
        archive.release();
        std::filesystem::rename(tmp, p_path);
    }

    Arrays load_npz(const std::filesystem::path &p_path)
    {
        const auto filename = detail::utf8(p_path);
        std::unique_ptr<zip_t, decltype(&zip_discard)> archive(zip_open(filename.c_str(), ZIP_RDONLY, nullptr),
                                                               zip_discard);
        detail::require(bool(archive), "Cannot open " + filename);
        Arrays arrays;
        for (zip_int64_t i = 0; i < zip_get_num_entries(archive.get(), 0); ++i)
        {
            zip_stat_t stat{};
            detail::require(zip_stat_index(archive.get(), i, 0, &stat) == 0 && stat.size >= 10, "Invalid NPZ entry");
            std::string name = stat.name;
            detail::require(name.ends_with(".npy"), "Unexpected NPZ field");
            name.resize(name.size() - 4);
            std::unique_ptr<zip_file_t, decltype(&zip_fclose)> file(zip_fopen_index(archive.get(), i, 0), zip_fclose);
            unsigned char prefix[10];
            detail::require(file && zip_fread(file.get(), prefix, 10) == 10 &&
                                std::memcmp(prefix, "\x93NUMPY\x01\x00", 8) == 0,
                            "Invalid NPY format");
            std::string header(prefix[8] + 256 * prefix[9], ' ');
            detail::require(zip_fread(file.get(), header.data(), header.size()) == zip_int64_t(header.size()) &&
                                header.find("'fortran_order': False") != std::string::npos,
                            "Expected C-order array");
            // String metadata describes the model and is not part of the numeric state.
            if (header.find("'<U") != std::string::npos)
            {
                continue;
            }
            auto type = header.find("'<f8'") != std::string::npos   ? at::kDouble
                        : header.find("'<f2'") != std::string::npos ? at::kHalf
                        : header.find("'|b1'") != std::string::npos ? at::kBool
                        : header.find("'<i4'") != std::string::npos ? at::kInt
                                                                    : at::kLong;
            detail::require(type != at::kLong || header.find("'<i8'") != std::string::npos, "Unsupported NPY dtype");
            auto start = header.find('('), end = header.find(')');
            detail::require(start < end && end < header.size(), "Invalid NPY shape");
            std::istringstream dims(header.substr(start + 1, end - start - 1));
            std::vector<int64_t> shape;
            size_t bytes = c10::elementSize(type);
            for (int64_t n; dims >> n;)
            {
                detail::require(n >= 0 && (!n || bytes <= stat.size / n), "Invalid NPY dimension");
                bytes *= n;
                shape.push_back(n);
                if (dims.peek() == ',')
                {
                    dims.get();
                }
            }
            detail::require(bytes + header.size() + 10 == stat.size, "Invalid NPY data size");
            auto value = at::empty(shape, type);
            detail::require(zip_fread(file.get(), value.data_ptr(), bytes) == zip_int64_t(bytes),
                            "Truncated NPZ field");
            arrays.emplace(name, std::move(value));
        }
        return arrays;
    }
}
