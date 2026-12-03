#include "dialog.h"
#include "release.h"

#include <iostream>
#include <stdexcept>

namespace
{
pico::Edition parseEdition(std::wstring_view name)
{
    if (name == L"standard")
    {
        return pico::Edition::standard;
    }
    if (name == L"lite")
    {
        return pico::Edition::lite;
    }
    if (name == L"experimental")
    {
        return pico::Edition::experimental;
    }
    if (name == L"xp-lite")
    {
        return pico::Edition::xpLite;
    }
    if (name == L"xp-extreme")
    {
        return pico::Edition::xpExtreme;
    }
    if (name == L"xp")
    {
        return pico::Edition::xpLegacy;
    }
    throw std::runtime_error("Unknown PE edition");
}

void usage(std::ostream& output)
{
    output << "Usage: PicoPE extract-dialog <raw|words|xp> <input.res> <output>\n"
           << "       PicoPE compact-pe <standard|lite|experimental|xp> <linked.exe> <output.exe>\n"
           << "       PicoPE verify <standard|lite|experimental|xp-lite|xp|xp-extreme> <image.exe>\n"
           << "       PicoPE pack-release --source-commit <hash> [--root <path>]\n"
           << "               [--experimental] [--legacy] [--extreme] [--verification-report <path>]\n";
}

pico::ReleaseOptions parseReleaseOptions(int argc, wchar_t** argv)
{
    pico::ReleaseOptions options;
    for (int index = 2; index < argc; ++index)
    {
        const std::wstring_view flag(argv[index]);
        if (flag == L"--experimental")
        {
            options.experimental = true;
        }
        else if (flag == L"--extreme")
        {
            options.extreme = true;
        }
        else if (flag == L"--legacy")
        {
            options.legacy = true;
        }
        else if (flag == L"--source-commit" || flag == L"--root" || flag == L"--verification-report")
        {
            pico::require(index + 1 < argc && !std::wstring_view(argv[index + 1]).starts_with(L"--"),
                "Missing value for " + pico::utf8(argv[index]));
            const auto* value = argv[++index];
            if (flag == L"--source-commit")
            {
                options.sourceCommit = pico::utf8(value);
            }
            else if (flag == L"--root")
            {
                options.root = value;
            }
            else
            {
                options.verificationReport = value;
            }
        }
        else
        {
            throw std::runtime_error("Unknown release option " + pico::utf8(argv[index]));
        }
    }
    return options;
}
}

int wmain(int argc, wchar_t** argv)
{
    try
    {
        if (argc == 5 && std::wstring_view(argv[1]) == L"extract-dialog")
        {
            const std::wstring_view format(argv[2]);
            pico::require(format == L"raw" || format == L"words" || format == L"xp",
                "Expected dialog format raw, words or xp");
            const auto mode = format == L"raw" ? pico::DialogFormat::raw :
                format == L"words" ? pico::DialogFormat::words : pico::DialogFormat::xp;
            pico::extractDialog(argv[3], argv[4], mode);
            return 0;
        }
        if (argc == 5 && std::wstring_view(argv[1]) == L"compact-pe")
        {
            const std::wstring_view mode(argv[2]);
            const bool experimental = mode == L"experimental" || mode == L"xp";
            pico::require(mode == L"standard" || mode == L"lite" || experimental,
                "Expected PE mode standard, lite, experimental or xp");
            const pico::fs::path input(argv[3]);
            const pico::fs::path destination(argv[4]);
            pico::require(!experimental || !pico::fs::exists(destination) ||
                !pico::fs::equivalent(input, destination), "The experimental PE needs a separate output file");
            const auto image = pico::readFile(argv[3]);
            if (experimental)
            {
                const auto edition = parseEdition(mode);
                const auto output = pico::compactExperimentalPe(image, edition == pico::Edition::xpLegacy);
                const pico::Pe pe(output);
                pico::verifyReleaseImage(pe, edition, edition != pico::Edition::xpLegacy && pe.plus, true);
                pico::writeFile(destination, output);
            }
            else
            {
                const auto output = pico::compactPe(image, mode == L"lite");
                pico::writeFile(destination, output ? pico::ByteView(*output) : pico::ByteView(image));
            }
            return 0;
        }
        if (argc >= 2 && std::wstring_view(argv[1]) == L"pack-release")
        {
            pico::packRelease(parseReleaseOptions(argc, argv));
            return 0;
        }
        if (argc == 4 && std::wstring_view(argv[1]) == L"verify")
        {
            const auto edition = parseEdition(argv[2]);
            const bool xp = edition == pico::Edition::xpLite || edition == pico::Edition::xpLegacy;
            const auto image = pico::readFile(argv[3]);
            if (edition == pico::Edition::xpExtreme)
            {
                pico::verifyXpExtreme(image);
            }
            else
            {
                const pico::Pe pe(image);
                pico::verifyReleaseImage(pe, edition, !xp && pe.plus, true);
            }
            std::cout << "Verified " << pico::utf8(argv[3]) << " (" << image.size() << " bytes)\n";
            return 0;
        }
        if (argc == 2 && std::wstring_view(argv[1]) == L"--help")
        {
            usage(std::cout);
            return 0;
        }
        usage(std::cerr);
        return 1;
    }
    catch (const std::exception& error)
    {
        std::cerr << "PicoPE: " << error.what() << '\n';
        return 1;
    }
}
