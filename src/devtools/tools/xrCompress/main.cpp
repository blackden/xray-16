// xrCompress (M3.6 #38): command line front end. Flags of the legacy MSVC tool, POSIX argv.

#include "xrCompress.h"

#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <vector>

namespace
{
void print_usage()
{
    std::printf("Usage:\n"
                "  xrCompress <folder> [-ltx <file.ltx> | -header <file>] [options]\n"
                "  xrCompress -diff /?             help on building a difference folder\n"
                "Options:\n"
                "  -xdb               pack into <folder>.xdb<N> (default <folder>.pack_#<N>)\n"
                "  -fast              fast compression (LZO1X-1)\n"
                "  -store             store files, no compression\n"
                "  -max_size <MB>     volume size limit, default and maximum %llu MB\n"
                "  -filename <name>   archive name (with extension); later volumes get 1, 2, ...\n"
                "  -ltx <file.ltx>    folders / files to pack:\n"
                "                       [include_folders]  <path> = <recurse>   (.\\ = root)\n"
                "                       [exclude_folders]  <path> = <recurse>\n"
                "                       [include_files]    <path>\n"
                "                       [options]          exclude_exts = *.ogm, *.bak\n"
                "                       [header]           copied into the archive header chunk\n"
                "  -header <file>     raw archive header chunk (without -ltx)\n",
                static_cast<unsigned long long>(xray::devtools::archive::max_volume_size / (1024 * 1024)));
}
} // namespace

int main(int argc, char* argv[])
{
    using namespace xray::devtools;
    const std::vector<std::string_view> args(argv + 1, argv + argc);
    for (const std::string_view arg : args)
    {
        if (arg == "-diff")
            return compress::RunDifference(args);
    }

    compress::Options options;
    for (std::size_t i = 0; i < args.size(); ++i)
    {
        const std::string_view arg = args[i];
        const bool has_value = i + 1 < args.size();
        if (arg == "-xdb")
            options.xdb = true;
        else if (arg == "-fast")
            options.fast = true;
        else if (arg == "-store")
            options.store = true;
        else if (arg == "-ltx" && has_value)
            options.ltx = args[++i];
        else if (arg == "-header" && has_value)
            options.header = args[++i];
        else if (arg == "-filename" && has_value)
            options.filename = args[++i];
        else if (arg == "-max_size" && has_value)
        {
            const unsigned long long mb = std::strtoull(std::string(args[++i]).c_str(), nullptr, 10);
            if (mb == 0)
            {
                std::fprintf(stderr, "ERROR: -max_size needs a positive number of MB\n");
                return 3;
            }
            options.max_size = mb * 1024 * 1024;
            if (options.max_size > archive::max_volume_size)
            {
                std::printf("~ -max_size above the 1900 MB maximum, using 1900 MB\n");
                options.max_size = archive::max_volume_size;
            }
        }
        else if (!arg.empty() && arg.front() != '-' && options.target.empty())
            options.target = arg;
        else
        {
            std::fprintf(stderr, "ERROR: unknown or incomplete option %.*s\n", static_cast<int>(arg.size()),
                         arg.data());
            print_usage();
            return 3;
        }
    }
    if (options.target.empty())
    {
        print_usage();
        return 3;
    }
    return compress::RunCompress(options);
}
