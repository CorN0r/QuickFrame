#include "app.hpp"
#include <sstream>

namespace qf {
bool Key::match(WPARAM key) const {
    if (vk!=key) return false;
    UINT pressed=(down(VK_CONTROL) ? MOD_CONTROL : 0) | (down(VK_SHIFT) ? MOD_SHIFT : 0) |
        (down(VK_MENU) ? MOD_ALT : 0) | ((down(VK_LWIN)||down(VK_RWIN)) ? MOD_WIN : 0);
    return modifiers==pressed;
}
Key parseKey(std::wstring text) {
    Key out;
    std::wistringstream input(lower(trim(text)));
    std::wstring token;
    while (std::getline(input,token,L'+')) {
        token=trim(token);
        if (token==L"ctrl" || token==L"control") out.modifiers|=MOD_CONTROL;
        else if (token==L"shift") out.modifiers|=MOD_SHIFT;
        else if (token==L"alt") out.modifiers|=MOD_ALT;
        else if (token==L"win") out.modifiers|=MOD_WIN;
        else if (token.size()>1 && token.front()==L'f') {
            if (auto f=integer(token.substr(1),1,24)) out.vk=VK_F1+*f-1;
        } else if (token==L"enter") out.vk=VK_RETURN;
        else if (token==L"space") out.vk=VK_SPACE;
        else if (token==L"insert") out.vk=VK_INSERT;
        else if (token==L"printscreen") out.vk=VK_SNAPSHOT;
        else if (token==L"backspace") out.vk=VK_BACK;
        else if (token==L"tab") out.vk=VK_TAB;
        else if (token==L"delete") out.vk=VK_DELETE;
        else if (token==L",") out.vk=VK_OEM_COMMA;
        else if (token==L".") out.vk=VK_OEM_PERIOD;
        else if (token.size()==1 && ((token[0]>=L'a' && token[0]<=L'z') || (token[0]>=L'0' && token[0]<=L'9'))) {
            out.vk=static_cast<UINT>(towupper(token[0]));
        }
    }
    return out;
}
Options::Options() {
    global={{L"snip",L"F1"},{L"paste",L"F3"},{L"toggle-images",L"Shift+F3"},
        {L"toggle-click-through",L"Ctrl+Shift+F3"},
        {L"snip --last -o clipboard",L"Ctrl+F1"},{L"snip --delay 3",L"Shift+F1"}};
    shortcuts={{L"copy",L"Ctrl+C"},{L"pin",L"Ctrl+T"},{L"save",L"Ctrl+S"},{L"quick",L"Ctrl+Shift+S"},
        {L"refresh",L"F5"},{L"ocr",L"Ctrl+O"},{L"print",L"Ctrl+P"},{L"undo",L"Ctrl+Z"},
        {L"redo",L"Ctrl+Y"},{L"history-prev",L","},{L"history-next",L"."}};
    refreshShortcutKeys();
}
void Options::refreshShortcutKeys() {
    shortcutKeys.clear();
    for (const auto& [name,key]:shortcuts) shortcutKeys[name]=parseKey(key);
}
bool Options::pressed(std::wstring_view command,WPARAM key) const {
    auto it=shortcutKeys.find(command);
    return it!=shortcutKeys.end() && it->second.match(key);
}
void Options::load(std::wstring_view values) {
    std::wistringstream input{std::wstring(values)};
    std::wstring line;
    while (std::getline(input,line)) {
        auto pos=line.find(L'=');
        if (pos==line.npos || trim(line).starts_with(L"#")) continue;
        auto name=trim(line.substr(0,pos));
        auto key=lower(name);
        auto value=trim(line.substr(pos+1));
        auto n=integer(value,0,2000);
        bool yes=value==L"1" || lower(value)==L"true";
        if (key==L"history") historyLimit=std::clamp(n.value_or(historyLimit),0,240);
        else if (key==L"recover") recoverLimit=std::clamp(n.value_or(recoverLimit),0,24);
        else if (key==L"quality") quality=std::clamp(n.value_or(quality),1,100);
        else if (key==L"radius") radius=std::clamp(n.value_or(radius),0,1024);
        else if (key==L"delay") delay=std::clamp(n.value_or(delay),0,120);
        else if (key==L"gif-fps") {
            if (n==10) gifFrameRate=GifFrameRate::Fps10;
            else if (n==15) gifFrameRate=GifFrameRate::Fps15;
        }
        else if (key==L"hot-corner") hotCorner=std::clamp(n.value_or(hotCorner),0,3);
        else if (key==L"magnifier-sample") magnifierZoom=std::clamp(n.value_or(magnifierZoom),5,23);
        else if (key==L"rgb") colorFormat=yes;
        else if (key==L"alpha-background") background=std::clamp(n.value_or(background),0,3);
        else if (key==L"text-pin-font-size")
            textPinFontSize=std::clamp(n.value_or(textPinFontSize),minTextCardFontSize,maxTextCardFontSize);
        else if (key==L"text-pin-background") {
            const auto mode=lower(value);
            if (mode==L"light") textPinBackground=TextPinBackground::Light;
            else if (mode==L"dark") textPinBackground=TextPinBackground::Dark;
            else if (mode==L"theme") textPinBackground=TextPinBackground::Theme;
        }
        else if (key==L"autosave") autosave=yes;
        else if (key==L"copy-as-file") copyAsFile=yes;
        else if (key==L"cursor") cursor=yes;
        else if (key==L"cancel-on-blur") cancelOnBlur=yes;
        else if (key==L"hide-pins") hidePins=yes;
        else if (key==L"magnifier") showMagnifier=yes;
        else if (key==L"start-with-windows") openOnStart=yes;
        else if (key==L"gesture") gesture=yes;
        else if (key==L"smooth") smooth=yes;
        else if (key==L"border") border=yes;
        else if (key==L"shadow") shadow=yes;
        else if (key==L"appearance") {
            const auto theme=lower(value);
            if (theme==L"porcelain") appearance=Appearance::Porcelain;
            else if (theme==L"system") appearance=Appearance::System;
            else if (theme==L"graphite") appearance=Appearance::Graphite;
        }
        else if (key==L"fetch-images") fetchImages=yes;
        else if (key==L"remember-pins") rememberPins=yes;
        else if (key==L"quick-folder" && !value.empty()) quickFolder=value;
        else if (key==L"ignore-apps") ignoreApps=value;
        else if (key==L"external-editor") externalEditor=value;
        else if (key==L"ocr-language") ocrLanguage=value;
        else if (key==L"ocr-program") ocrProgram=value;
        else if (key==L"tray-left") trayLeft=value;
        else if (key==L"tray-middle") trayMiddle=value;
        else if (key==L"tray-double") trayDouble=value;
        else if (key==L"tray-icon") outlineIcon=lower(value)==L"outline";
        else if (key.starts_with(L"global.")) global[name.substr(7)]=value;
        else if (key.starts_with(L"key.")) shortcuts[key.substr(4)]=value;
        else if (key==L"palette") {
            std::wistringstream colors(value);
            std::wstring candidate;
            std::vector<Pixel> selected;
            while (selected.size()<14 && std::getline(colors,candidate,L';')) {
                if (auto color=parseColor(candidate)) selected.push_back(*color);
            }
            if (!selected.empty()) palette=std::move(selected);
        }
    }
    refreshShortcutKeys();
}
std::wstring Options::serialize() const {
    std::wostringstream out;
    out<<L"# QuickFrame 设置\r\n# 开关用 0 或 1。快捷键留空即可关闭。\r\n"
       <<L"quick-folder="<<quickFolder.wstring()<<L"\r\nhistory="<<historyLimit<<L"\r\nrecover="<<recoverLimit
       <<L"\r\nquality="<<quality<<L"\r\nradius="<<radius<<L"\r\ndelay="<<delay<<L"\r\ngif-fps="<<gifFps()
       <<L"\r\nhot-corner="<<hotCorner<<L"\r\nmagnifier-sample="<<magnifierZoom<<L"\r\nrgb="<<colorFormat
       <<L"\r\nalpha-background="<<background
       <<L"\r\ntext-pin-font-size="<<textPinFontSize
       <<L"\r\ntext-pin-background="<<(textPinBackground==TextPinBackground::Dark ? L"dark" :
           textPinBackground==TextPinBackground::Theme ? L"theme" : L"light")
       <<L"\r\nautosave="<<autosave<<L"\r\ncopy-as-file="<<copyAsFile
       <<L"\r\ncursor="<<cursor<<L"\r\ncancel-on-blur="<<cancelOnBlur<<L"\r\nhide-pins="<<hidePins
       <<L"\r\nmagnifier="<<showMagnifier<<L"\r\nstart-with-windows="<<openOnStart<<L"\r\ngesture="<<gesture
       <<L"\r\nsmooth="<<smooth<<L"\r\nborder="<<border<<L"\r\nshadow="<<shadow
       <<L"\r\nappearance="<<(appearance==Appearance::System ? L"system" :
           appearance==Appearance::Graphite ? L"graphite" : L"porcelain")
       <<L"\r\nfetch-images="<<fetchImages<<L"\r\nremember-pins="<<rememberPins
       <<L"\r\nignore-apps="<<ignoreApps<<L"\r\nexternal-editor="<<externalEditor
       <<L"\r\nocr-language="<<ocrLanguage<<L"\r\nocr-program="<<ocrProgram
       <<L"\r\ntray-left="<<trayLeft<<L"\r\ntray-middle="<<trayMiddle<<L"\r\ntray-double="<<trayDouble
       <<L"\r\ntray-icon="<<(outlineIcon ? L"outline" : L"amber")
       <<L"\r\n# 调整 palette 中的顺序即可重排色板。\r\npalette=";
    for (size_t i=0;i<palette.size();++i) out<<(i ? L";" : L"")<<colorText(palette[i],false,true);
    out<<L"\r\n\r\n# global. 后是命令，等号后是全局快捷键。\r\n";
    for (const auto& [name,key]:global) out<<L"global."<<name<<L"="<<key<<L"\r\n";
    out<<L"\r\n# key. 后是工作台操作，等号后是应用内快捷键。\r\n";
    for (const auto& [name,key]:shortcuts) out<<L"key."<<name<<L"="<<key<<L"\r\n";
    return out.str();
}
}
