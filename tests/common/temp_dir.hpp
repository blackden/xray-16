#pragma once

// Scratch directories for the L0 CTest suite (M2.3 #25): a unique directory under
// std::filesystem::temp_directory_path(), removed recursively on destruction. Std-only.

#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <system_error>

namespace xr_test
{
class TempDir
{
public:
    explicit TempDir(const char* tag)
    {
        std::random_device rd;
        const std::filesystem::path base = std::filesystem::temp_directory_path();
        for (int attempt = 0; attempt < 100; ++attempt)
        {
            const std::filesystem::path p = base / (std::string("xr_l0_") + tag + "_" + std::to_string(rd()));
            std::error_code ec;
            if (std::filesystem::create_directory(p, ec))
            {
                path_ = p;
                return;
            }
        }
    }
    ~TempDir()
    {
        std::error_code ec;
        if (!path_.empty())
            std::filesystem::remove_all(path_, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    const std::filesystem::path& path() const { return path_; }
    bool ok() const { return !path_.empty(); }

private:
    std::filesystem::path path_;
};

inline void WriteFile(const std::filesystem::path& p, const std::string& content)
{
    std::ofstream(p, std::ios::binary) << content;
}

inline std::string ReadFile(const std::filesystem::path& p)
{
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}
} // namespace xr_test
