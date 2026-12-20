#include "utils/npz.h"
#include "utils/npz_reader.h"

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
        Arrays arrays;
        detail::read_npz(
            p_path,
            [&](const std::string &name, const std::string &type, const std::vector<int64_t> &shape, size_t)
            {
                const auto dtype = type == "<f8"   ? at::kDouble
                                   : type == "<f2" ? at::kHalf
                                   : type == "|b1" ? at::kBool
                                   : type == "<i4" ? at::kInt
                                                   : at::kLong;
                return arrays.emplace(name, at::empty(shape, dtype)).first->second.data_ptr();
            });
        return arrays;
    }
}
