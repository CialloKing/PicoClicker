#include "dialog.h"

#include <iostream>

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
        pico::require(false, "Usage: PicoClickerTools extract-dialog <raw|words|xp> <input.res> <output>");
        return 1;
    }
    catch (const std::exception& error)
    {
        std::cerr << "PicoClickerTools: " << error.what() << '\n';
        return 1;
    }
}
