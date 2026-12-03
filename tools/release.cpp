#include "release.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace pico
{
namespace
{
struct Target
{
    Edition edition;
    const char* stem;
    const char* title;
    bool x64;
    std::size_t budget;

    bool xp() const
    {
        return edition == Edition::xpLite || edition == Edition::xpLegacy || edition == Edition::xpExtreme;
    }

    const char* arch() const
    {
        return x64 ? "x64" : "x86";
    }
};

constexpr Target targets[]
{
    {Edition::standard, "PicoClicker", "普通版", false, 9 * 1024},
    {Edition::standard, "PicoClicker", "普通版", true, 13 * 1024},
    {Edition::lite, "PicoClicker-Lite", "极限精简版", false, 6 * 1024},
    {Edition::lite, "PicoClicker-Lite", "极限精简版", true, 7680},
    {Edition::experimental, "PicoClicker-Experimental", "实验性极简版", false, 6 * 1024},
    {Edition::experimental, "PicoClicker-Experimental", "实验性极简版", true, 7680},
    {Edition::xpLite, "PicoClicker-XP-Lite", "XP Lite", false, 6 * 1024},
    {Edition::xpExtreme, "PicoClicker-XP-Extreme", "XP Extreme", false, 1023},
    {Edition::xpLegacy, "PicoClicker-XP-Legacy", "XP Legacy", false, 1394}
};

struct Build
{
    std::string name;
    std::string toolchain;
    Bytes bytes;
    const Target& target;
};

class Sha256
{
public:
    Sha256()
    {
        require(BCryptOpenAlgorithmProvider(&provider, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0,
            "Cannot open the Windows SHA-256 provider");
    }

    ~Sha256()
    {
        BCryptCloseAlgorithmProvider(provider, 0);
    }

    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;

    std::string hash(Bytes& bytes) const
    {
        require(bytes.size() <= std::numeric_limits<ULONG>::max(), "Release image is too large to hash");
        std::array<UCHAR, 32> digest{};
        require(BCryptHash(provider, nullptr, 0, bytes.data(), static_cast<ULONG>(bytes.size()),
            digest.data(), static_cast<ULONG>(digest.size())) >= 0, "Cannot compute the release SHA-256");
        constexpr char digits[] = "0123456789abcdef";
        std::string result;
        for (const auto byte : digest)
        {
            result += digits[byte >> 4];
            result += digits[byte & 15];
        }
        return result;
    }

private:
    BCRYPT_ALG_HANDLE provider{};
};

class ReleaseLock
{
public:
    explicit ReleaseLock(const fs::path& path)
        : file(CreateFileW(path.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr))
    {
        require(file != INVALID_HANDLE_VALUE, "Cannot lock release output " + utf8(path));
    }

    ~ReleaseLock()
    {
        CloseHandle(file);
    }

    ReleaseLock(const ReleaseLock&) = delete;
    ReleaseLock& operator=(const ReleaseLock&) = delete;

private:
    HANDLE file;
};

class ReleaseDirectory
{
public:
    explicit ReleaseDirectory(const fs::path& output) : destination(output)
    {
        unsigned sequence = 0;
        do
        {
            staging = output.parent_path() / (L"." + output.filename().wstring() + L"-" +
                std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(sequence++) + L".tmp");
        }
        while (!fs::create_directory(staging));
    }

    ~ReleaseDirectory()
    {
        if (cleanup)
        {
            std::error_code ignored;
            fs::remove_all(staging, ignored);
        }
    }

    ReleaseDirectory(const ReleaseDirectory&) = delete;
    ReleaseDirectory& operator=(const ReleaseDirectory&) = delete;

    fs::path pending() const
    {
        return staging / "new";
    }

    void publish()
    {
        const auto next = pending();
        const auto previous = staging / "previous";
        const bool hasPrevious = fs::exists(destination);
        if (hasPrevious)
        {
            // Keep files managed by the caller, including editions from a previous invocation.
            for (const auto& entry : fs::directory_iterator(destination))
            {
                const auto target = next / entry.path().filename();
                if (!fs::exists(target))
                {
                    fs::copy(entry.path(), target, fs::copy_options::recursive | fs::copy_options::copy_symlinks);
                }
            }
            fs::rename(destination, previous);
        }

        // Publish only a complete directory and restore the previous one if the swap fails.
        std::error_code failure;
        fs::rename(next, destination, failure);
        if (failure && hasPrevious)
        {
            std::error_code rollback;
            fs::rename(previous, destination, rollback);
            if (rollback)
            {
                cleanup = false;
                throw std::runtime_error("Cannot restore the previous release from " + utf8(previous));
            }
        }
        if (failure)
        {
            throw fs::filesystem_error("Cannot publish the release", next, destination, failure);
        }
    }

private:
    fs::path destination;
    fs::path staging;
    bool cleanup = true;
};

bool isVersion(std::string_view text)
{
    for (int item = 0; item < 3; ++item)
    {
        const auto dot = text.find('.');
        const auto number = text.substr(0, dot);
        if (number.empty() || number.find_first_not_of("0123456789") != text.npos ||
            (dot == text.npos) != (item == 2))
        {
            return false;
        }
        if (dot != text.npos)
        {
            text.remove_prefix(dot + 1);
        }
    }
    return true;
}

std::pair<std::string, std::string> readMetadata(const fs::path& folder)
{
    const auto bytes = readFile(folder / "release-info.txt");
    std::istringstream input(std::string(bytes.begin(), bytes.end()));
    std::string version, toolchain, extra;
    const bool haveTwoLines = static_cast<bool>(std::getline(input, version)) &&
        static_cast<bool>(std::getline(input, toolchain));
    for (auto* line : {&version, &toolchain})
    {
        if (line->ends_with('\r'))
        {
            line->pop_back();
        }
    }
    require(haveTwoLines && !std::getline(input, extra) && isVersion(version) && !toolchain.empty(),
        "Invalid release metadata in " + utf8(folder));
    return {std::move(version), std::move(toolchain)};
}

std::string readReport(const fs::path& path)
{
    if (path.empty())
    {
        return {};
    }
    const auto bytes = readFile(path);
    std::string text(bytes.begin(), bytes.end());
    if (text.starts_with("\xef\xbb\xbf"))
    {
        text.erase(0, 3);
    }
    else if (text.starts_with("\xff\xfe") || text.starts_with("\xfe\xff"))
    {
        // Windows PowerShell can leave existing verification reports in UTF-16.
        require(bytes.size() % 2 == 0 && bytes.size() <= INT_MAX, "Invalid UTF-16 verification report");
        std::wstring wide;
        const bool little = bytes.front() == 0xff;
        for (std::size_t offset = 2; offset < bytes.size(); offset += 2)
        {
            const auto high = bytes[offset + (little ? 1 : 0)];
            const auto low = bytes[offset + (little ? 0 : 1)];
            wide.push_back(static_cast<wchar_t>((high << 8) | low));
        }
        text.clear();
        if (!wide.empty())
        {
            const auto size = static_cast<int>(wide.size());
            const auto count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), size,
                nullptr, 0, nullptr, nullptr);
            require(count > 0, "Invalid UTF-16 verification report");
            text.resize(count);
            require(WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), size,
                text.data(), count, nullptr, nullptr) == count, "Cannot convert verification report to UTF-8");
        }
    }
    constexpr auto whitespace = " \t\r\n\f\v";
    const auto first = text.find_first_not_of(whitespace);
    if (first == text.npos)
    {
        return {};
    }
    return text.substr(first, text.find_last_not_of(whitespace) - first + 1);
}

Build prepareBuild(const fs::path& root, const Target& target, std::string& releaseVersion)
{
    const auto folder = root / "build" / (target.xp() ? "release-xp-x86" : std::string("release-") + target.arch());
    auto [version, toolchain] = readMetadata(folder);
    if (releaseVersion.empty())
    {
        releaseVersion = version;
    }
    require(version == releaseVersion, "All builds must use the same version: " + utf8(folder));
    const auto input = folder / (std::string(target.stem) + ".exe");
    const bool experimental = target.edition == Edition::experimental;
    const bool xp = target.edition == Edition::xpLegacy;
    auto bytes = readFile(input);
    auto mapImage = input;
    try
    {
        if ((!target.xp() && !experimental) || target.edition == Edition::xpLite)
        {
            // XP Lite reuses the read-only section's alignment space for relocations.
            if (auto compact = compactPe(bytes, target.edition == Edition::lite))
            {
                bytes = std::move(*compact);
            }
        }
        require(bytes.size() <= target.budget, std::to_string(bytes.size()) + " bytes exceeds the "
            + std::to_string(target.budget) + "-byte budget");
        if (experimental || xp)
        {
            mapImage = folder / (std::string(target.stem) + "-linked.exe");
        }
        const bool lld = toolchain.starts_with("clang-cl ") && toolchain.ends_with(" + LLD");
        if (target.edition == Edition::xpExtreme)
        {
            verifyXpExtreme(bytes);
            toolchain += " + Crinkler (TINYHEADER)";
        }
        else
        {
            verifyReleaseImage(Pe(bytes), target.edition, target.x64, lld, mapImage);
        }
        if (experimental || xp)
        {
            // Structural validation checks the published bytes. Repacking also detects stale builds.
            require(compactExperimentalPe(readFile(mapImage), xp) == bytes,
                "Packed image differs from the linked input. Rebuild the target");
        }
    }
    catch (const std::exception& error)
    {
        throw std::runtime_error(utf8(input) + ": " + error.what());
    }
    return {std::string(target.stem) + "-" + version + "-" + target.arch() + ".exe",
        std::move(toolchain), std::move(bytes), target};
}
}

void packRelease(const ReleaseOptions& options)
{
    const auto& commit = options.sourceCommit;
    require((commit.size() == 40 || commit.size() == 64) &&
        commit.find_first_not_of("0123456789abcdef") == commit.npos, "Invalid Git source commit");
    const auto report = readReport(options.verificationReport);
    std::vector<Build> builds;
    std::string version;
    std::size_t xpLiteSize = 0;
    for (const auto& target : targets)
    {
        if ((target.edition == Edition::experimental && !options.experimental) || (target.edition == Edition::xpExtreme ? !options.extreme : (target.xp() && !options.legacy)))
        {
            continue;
        }
        auto build = prepareBuild(options.root, target, version);
        if (target.edition == Edition::xpLite)
        {
            xpLiteSize = build.bytes.size();
        }
        if (target.edition == Edition::xpLegacy)
        {
            require(build.bytes.size() < xpLiteSize, "XP Legacy must be smaller than XP Lite");
        }
        builds.push_back(std::move(build));
    }

    std::ostringstream notes, checksums;
    notes << "# PicoClicker v" << version << "\r\n\r\n源码提交 " << commit << "\r\n\r\n"
          << "| 版本 | 架构 | 文件 | 字节数 | 工具链 |\r\n| --- | --- | --- | ---: | --- |\r\n";
    const Sha256 digest;
    for (auto& build : builds)
    {
        notes << "| " << build.target.title << " | " << build.target.arch() << " | " << build.name
              << " | " << build.bytes.size() << " | " << build.toolchain << " |\r\n";
        checksums << digest.hash(build.bytes) << "  " << build.name << "\r\n";
    }
    notes << "\r\n普通版、Lite 和现代 Experimental 均直接导入 Kernel32.dll 和 User32.dll，并保留 ASLR、DEP、CFG 和栈保护。\r\n";
    if (options.experimental)
    {
        notes << "\r\nExperimental 启动时不主动请求提升权限。需要向高权限窗口发送点击时，可以手动以管理员身份运行。\r\n"
              << "\r\n现代 PicoClicker-Experimental 构建采用实验性 PE 布局。需要兼容常规 PE 工具或其他 Windows 版本时，请选用普通版或 Lite。\r\n";
    }
    if (options.legacy)
    {
        notes << "\r\nXP 两个版本使用 Windows 5.01 子系统和 XP 可用的系统 API。XP Legacy 以普通 WM_TIMER 处理连点，实际间隔受系统定时器分辨率和消息队列调度影响。"
              << "XP Legacy 使用紧凑实验性 PE 布局、英文界面且不含应用清单资源。为减小体积，XP Legacy 不启用 CFG 和栈 Cookie，也不含 Load Config。\r\n";
    }
    if (!report.empty())
    {
        notes << "\r\n" << report << "\r\n";
    }

    // Validate and hash every requested image before touching the release directory.
    const auto parent = options.root / "dist";
    fs::create_directories(parent);
    const ReleaseLock lock(parent / (".v" + version + ".lock"));
    ReleaseDirectory release(parent / ("v" + version));
    const auto pending = release.pending();
    fs::create_directory(pending);
    for (const auto& build : builds)
    {
        writeFile(pending / build.name, build.bytes);
    }
    writeFile(pending / "RELEASE_NOTES.md", notes.str());
    writeFile(pending / "SHA256SUMS.txt", checksums.str());
    release.publish();
    for (const auto& build : builds)
    {
        std::cout << build.name << "  " << build.bytes.size() << " bytes\n";
    }
}
}
