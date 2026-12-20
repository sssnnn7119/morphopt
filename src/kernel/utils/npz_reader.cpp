#include "utils/npz_reader.h"
#include "utils/platform.h"

#include <zip.h>

#include <cstring>
#include <memory>
#include <sstream>

namespace morphopt::detail
{
    void read_npz(const std::filesystem::path &p_path,
                  const std::function<void *(const std::string &, const std::string &, const std::vector<int64_t> &,
                                             size_t)> &p_allocate)
    {
        const auto filename = utf8(p_path);
        std::unique_ptr<zip_t, decltype(&zip_discard)> archive(zip_open(filename.c_str(), ZIP_RDONLY, nullptr),
                                                               zip_discard);
        require(bool(archive), "Cannot open " + filename);
        for (zip_int64_t i = 0; i < zip_get_num_entries(archive.get(), 0); ++i)
        {
            zip_stat_t stat{};
            require(zip_stat_index(archive.get(), i, 0, &stat) == 0 && stat.size >= 10, "Invalid NPZ entry");
            std::string name = stat.name;
            require(name.ends_with(".npy"), "Unexpected NPZ field");
            name.resize(name.size() - 4);
            require(zip_name_locate(archive.get(), stat.name, 0) == i, "Duplicate NPZ field");
            std::unique_ptr<zip_file_t, decltype(&zip_fclose)> file(zip_fopen_index(archive.get(), i, 0), zip_fclose);
            unsigned char prefix[10];
            require(file && zip_fread(file.get(), prefix, 10) == 10 && std::memcmp(prefix, "\x93NUMPY\x01\x00", 8) == 0,
                    "Invalid NPY format");
            std::string header(prefix[8] + 256 * prefix[9], ' ');
            require(zip_fread(file.get(), header.data(), header.size()) == zip_int64_t(header.size()) &&
                        header.find("'fortran_order': False") != std::string::npos,
                    "Expected C-order array");
            // String metadata describes the model and is not part of the numeric state.
            if (header.find("'<U") != std::string::npos)
            {
                continue;
            }
            const auto type = header.find("'<f8'") != std::string::npos   ? "<f8"
                              : header.find("'<f2'") != std::string::npos ? "<f2"
                              : header.find("'|b1'") != std::string::npos ? "|b1"
                              : header.find("'<i4'") != std::string::npos ? "<i4"
                              : header.find("'<i8'") != std::string::npos ? "<i8"
                                                                          : nullptr;
            require(type != nullptr, "Unsupported NPY dtype");
            auto start = header.find('('), end = header.find(')');
            require(start < end && end < header.size(), "Invalid NPY shape");
            std::istringstream dims(header.substr(start + 1, end - start - 1));
            std::vector<int64_t> shape;
            size_t bytes = type[2] - '0';
            for (int64_t n; dims >> n;)
            {
                require(n >= 0 && (!n || bytes <= stat.size / n), "Invalid NPY dimension");
                bytes *= n;
                shape.push_back(n);
                if (dims.peek() == ',')
                {
                    dims.get();
                }
            }
            require(stat.size >= 10 + header.size() && bytes == stat.size - header.size() - 10,
                    "Invalid NPY data size");
            auto *buffer = p_allocate(name, type, shape, bytes);
            require(bytes == 0 || zip_fread(file.get(), buffer, bytes) == zip_int64_t(bytes), "Truncated NPZ field");
        }
    }

    NumericArrays read_npz(const std::filesystem::path &p_path)
    {
        NumericArrays arrays;
        read_npz(p_path,
                 [&](const std::string &name, const std::string &type, const std::vector<int64_t> &, size_t bytes)
                 {
                     auto &array = arrays[name];
                     array.m_type = type;
                     array.m_bytes.resize(bytes);
                     return array.m_bytes.data();
                 });
        return arrays;
    }
}
