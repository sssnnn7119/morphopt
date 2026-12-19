#include "shapeopt/surfaces/npz.h"
#include "optcore/task.h"

#include <ATen/ATen.h>
#include <zip.h>
#include <cstring>
#include <sstream>

namespace morphopt
{
    void save_npz(const std::filesystem::path &p_path, const Arrays &p_arrays)
    {
        const auto tmp = p_path.string() + ".tmp";
        std::vector<std::string> files;
        files.reserve(p_arrays.size());
        std::unique_ptr<zip_t, decltype(&zip_discard)> archive(
            zip_open(tmp.c_str(), ZIP_CREATE | ZIP_TRUNCATE, nullptr), zip_discard);
        detail::require(bool(archive), "Cannot create " + tmp);
        for (const auto &[name, array] : p_arrays)
        {
            const auto a = array.cpu().contiguous();
            const auto type = a.scalar_type();
            detail::require(type == at::kDouble || type == at::kLong || type == at::kInt,
                            "Unsupported checkpoint type");
            std::string header = "{'descr': '";
            header += type == at::kDouble ? "<f8" : type == at::kInt ? "<i4" : "<i8";
            header += "', 'fortran_order': False, 'shape': (";
            for (auto n : a.sizes())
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
            if (a.numel())
            {
                file.append(static_cast<const char *>(a.const_data_ptr()), a.nbytes());
            }
            auto *source = zip_source_buffer(archive.get(), file.data(), file.size(), 0);
            detail::require(source != nullptr, "Cannot create NPZ source");
            if (zip_file_add(archive.get(), (name + ".npy").c_str(), source, 0) < 0)
            {
                zip_source_free(source);
                throw std::runtime_error("Cannot write " + name);
            }
        }
        detail::require(zip_close(archive.get()) == 0, "Cannot finish " + tmp);
        archive.release();
        std::filesystem::rename(tmp, p_path);
    }

    Arrays load_npz(const std::filesystem::path &p_path)
    {
        std::unique_ptr<zip_t, decltype(&zip_discard)> archive(zip_open(p_path.c_str(), ZIP_RDONLY, nullptr),
                                                               zip_discard);
        detail::require(bool(archive), "Cannot open " + p_path.string());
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
            detail::require(zip_fread(file.get(), header.data(), header.size()) == long(header.size()) &&
                                header.find("'fortran_order': False") != std::string::npos,
                            "Expected C-order array");
            auto type = header.find("'<f8'") != std::string::npos   ? at::kDouble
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
            detail::require(zip_fread(file.get(), value.data_ptr(), bytes) == long(bytes), "Truncated NPZ field");
            arrays.emplace(name, std::move(value));
        }
        return arrays;
    }
}
