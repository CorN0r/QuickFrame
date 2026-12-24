#pragma once
#include "core.hpp"

namespace qf {
std::optional<std::wstring> prompt(HWND owner,std::wstring_view title,std::wstring_view label,
    std::wstring_view value,bool light);
void showTextResult(HWND owner,std::wstring_view title,std::wstring_view value,bool copied,bool light,
    Picture source={},std::function<void(std::wstring_view)> pinAction={});
bool confirm(HWND owner,std::wstring_view title,std::wstring_view label,std::wstring_view action,bool light);
void showHelp(HWND owner,std::wstring_view title,std::wstring_view value,bool light);
std::optional<Pixel> colorDialog(HWND owner,Pixel color,bool light);
}
