#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <unordered_map>
#include <variant>
#include <stdexcept>
#include <cmath>
#include <random>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <chrono>
#include <thread>
#include <cstdint>
#include <cstring>
#include "../include/facode_bridge.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#endif

using namespace std;
namespace fs = std::filesystem;

using Value = variant<monostate, double, string, bool>;

// Resolve resources relative to facode.exe, not the caller's working directory.
fs::path executableDirectory() {
#ifdef _WIN32
    vector<wchar_t> buffer(32768, L'\0');
    DWORD length = GetModuleFileNameW(nullptr, buffer.data(),
                                      static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size())
        throw runtime_error("Cannot determine FACode executable directory");
    return fs::path(wstring(buffer.data(), length)).parent_path();
#else
    return fs::current_path();
#endif
}


// -----------------------------------------------------------------------------
// FACode Core Bridge: native C++ extensions loaded from library folders.
// A bridge exports: FACODE_BRIDGE_EXPORT int facode_bridge_init(const FACodeHostAPI*).
// -----------------------------------------------------------------------------
class BridgeManager {
#ifdef _WIN32
    struct RegistrationContext {
        BridgeManager* manager = nullptr;
        string libraryName;
        vector<string>* addedNames = nullptr;
    };

    vector<HMODULE> modules;
#endif
    unordered_map<string, FACodeBridgeFunction> functions;

#ifdef _WIN32
    static bool validFunctionName(const string& name) {
        if (name.empty() ||
            !(isalpha((unsigned char)name[0]) || name[0] == '_'))
            return false;
        for (unsigned char c : name)
            if (!(isalnum(c) || c == '_')) return false;
        return true;
    }

    static int registerFunction(
        void* hostContext,
        const char* name,
        FACodeBridgeFunction function
    ) {
        if (!hostContext || !name || !function) return 0;

        auto* context = static_cast<RegistrationContext*>(hostContext);
        if (!context->manager || !context->addedNames) return 0;

        string localName(name);
        if (!validFunctionName(localName)) return 0;

        string fullName = context->libraryName + "." + localName;
        if (context->manager->functions.count(fullName)) return 0;

        context->manager->functions.emplace(fullName, function);
        context->addedNames->push_back(fullName);
        return 1;
    }

    static wstring quote(const fs::path& path) {
        return L"\"" + path.wstring() + L"\"";
    }

    static bool needsRebuild(
        const fs::path& dll,
        const fs::path& source,
        const fs::path& header
    ) {
        if (!fs::exists(dll)) return true;
        auto dllTime = fs::last_write_time(dll);
        if (fs::exists(source) && fs::last_write_time(source) > dllTime)
            return true;
        if (fs::exists(header) && fs::last_write_time(header) > dllTime)
            return true;
        return false;
    }

    static void buildBridge(
        const fs::path& source,
        const fs::path& header,
        const fs::path& projectRoot,
        const fs::path& cacheDir,
        const string& libraryName,
        const fs::path& dll
    ) {
        (void)header; // Used by needsRebuild(); include path is projectRoot/include.
        fs::create_directories(cacheDir);

        fs::path importLib = cacheDir / (libraryName + "_bridge.lib");
        fs::path pdb = cacheDir / (libraryName + "_bridge.pdb");
        wstring command =
            L"cl.exe /nologo /std:c++20 /EHsc /LD /O2 /utf-8 /W4 "
            L"/I " + quote(projectRoot / L"include") +
            L" /Fo" + quote(cacheDir / fs::path(libraryName + "_bridge.obj")) +
            L" " + quote(source) +
            L" /link /OUT:" + quote(dll) +
            L" /IMPLIB:" + quote(importLib) +
            L" /PDB:" + quote(pdb);

        wcout << L"[FACode] Building native bridge: "
              << source.filename().wstring() << L"\\n";

        int result = _wsystem(command.c_str());
        if (result != 0 || !fs::exists(dll))
            throw runtime_error(
                "Failed to compile core_bridge.cpp for library '" +
                libraryName +
                "'. Check that MSVC Developer PowerShell is active."
            );
    }
#endif

public:
    BridgeManager() = default;
    BridgeManager(const BridgeManager&) = delete;
    BridgeManager& operator=(const BridgeManager&) = delete;

    ~BridgeManager() {
#ifdef _WIN32
        for (auto it = modules.rbegin(); it != modules.rend(); ++it)
            if (*it) FreeLibrary(*it);
#endif
    }

    bool has(const string& name) const {
        return functions.find(name) != functions.end();
    }

    Value invoke(const string& name, const vector<Value>& args) const {
        auto it = functions.find(name);
        if (it == functions.end())
            throw runtime_error("Unknown native bridge function: " + name);

        FACodeBridgeFunction function = it->second;

        vector<string> stringStorage;
        stringStorage.reserve(args.size());
        for (const auto& value : args)
            if (holds_alternative<string>(value))
                stringStorage.push_back(get<string>(value));

        vector<FACodeValue> nativeArgs(args.size());
        size_t stringIndex = 0;
        for (size_t i = 0; i < args.size(); ++i) {
            FACodeValue v{};
            if (holds_alternative<monostate>(args[i])) {
                v.type = FACODE_NULL;
            } else if (holds_alternative<double>(args[i])) {
                v.type = FACODE_NUMBER;
                v.number = get<double>(args[i]);
            } else if (holds_alternative<string>(args[i])) {
                v.type = FACODE_STRING;
                const string& str = stringStorage[stringIndex++];
                v.string_data = str.data();
                v.string_size = str.size();
            } else if (holds_alternative<bool>(args[i])) {
                v.type = FACODE_BOOL;
                v.boolean = get<bool>(args[i]) ? 1 : 0;
            }
            nativeArgs[i] = v;
        }

        FACodeValue nativeResult{};
        char error[1024]{};
        int status = function(
            nativeArgs.data(), nativeArgs.size(),
            &nativeResult, error, sizeof(error)
        );

        if (status != 0) {
            string message = error[0] ? error : "Native bridge function failed";
            throw runtime_error(name + ": " + message);
       }

        switch (nativeResult.type) {
        case FACODE_NULL:
            return {};
        case FACODE_NUMBER:
            return nativeResult.number;
        case FACODE_BOOL:
            return nativeResult.boolean != 0;
        case FACODE_STRING:
            if (nativeResult.string_size > 16 * 1024 * 1024)
                throw runtime_error(name + ": returned string is too large");
            if (nativeResult.string_size && !nativeResult.string_data)
                throw runtime_error(name + ": returned an invalid string");
            return string(
                nativeResult.string_data ? nativeResult.string_data : "",
                nativeResult.string_size
            );
        default:
            throw runtime_error(name + ": returned an invalid FACodeValue type");
        }
    }


void loadBridge(
    const fs::path& libraryPath,
    const string& libraryName,
    const fs::path& projectRoot
) {
    (void)projectRoot;

    fs::path bridgeSource = libraryPath / "core_bridge.cpp";
    fs::path dll = libraryPath / (libraryName + "_bridge.dll");

#ifdef _WIN32

    // Pure FACode libraries do not need a native bridge.
    if (!fs::exists(dll)) {
        if (fs::exists(bridgeSource)) {
            throw runtime_error(
                "Native bridge DLL is missing for library '" +
                libraryName + "'. Expected: " + dll.string() +
                ". Build the DLL once and place it beside core_bridge.cpp."
            );
        }
        return;
    }

    // Load an already compiled native plugin.
    HMODULE module = LoadLibraryW(dll.c_str());

    if (!module) {
        DWORD errorCode = GetLastError();

        throw runtime_error(
            "Cannot load native bridge DLL for '" +
            libraryName + "'. Windows error: " +
            to_string(errorCode)
        );
    }

    // Find the plugin entry point.
    auto init = reinterpret_cast<FACodeBridgeInit>(
        GetProcAddress(module, "facode_bridge_init")
    );

    if (!init) {
        FreeLibrary(module);

        throw runtime_error(
            "Bridge entry point facode_bridge_init not found: " +
            libraryName
        );
    }

    // Prepare the host API.
    vector<string> addedNames;

    RegistrationContext context{
        this,
        libraryName,
        &addedNames
    };

    FACodeHostAPI api{};

    api.abi_version = FACODE_BRIDGE_ABI_VERSION;
    api.struct_size = sizeof(FACodeHostAPI);
    api.host_context = &context;
    api.register_function = &BridgeManager::registerFunction;

    // Initialize the plugin.
    int result = init(&api);

    if (result != 0) {
        for (const string& name : addedNames)
            functions.erase(name);

        FreeLibrary(module);

        throw runtime_error(
            "Bridge initialization failed for library: " +
            libraryName
        );
    }

    // Keep the DLL loaded while its functions are registered.
    modules.push_back(module);

    cout << "[FACode] Loaded native bridge: "
         << libraryName << "\n";

#else

    throw runtime_error(
        "Native bridge DLL loading is not supported on this platform yet."
    );

#endif
}
}; // конец класса BridgeManager


struct Token {
    string text;
    int line = 1;
};

class ReturnException {
public:
    Value value;
    explicit ReturnException(Value v) : value(move(v)) {}
};

string trim(string s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

string readFile(const fs::path& path) {
    ifstream f(path, ios::binary);
    if (!f) throw runtime_error("Cannot open file: " + path.string());
    stringstream ss;
    ss << f.rdbuf();
    string result = ss.str();
    if (result.size() >= 3 &&
        (unsigned char)result[0] == 0xEF &&
        (unsigned char)result[1] == 0xBB &&
        (unsigned char)result[2] == 0xBF)
        result.erase(0, 3);
    return result;
}

string valueToString(const Value& v) {
    if (holds_alternative<monostate>(v)) return "null";
    if (holds_alternative<string>(v)) return get<string>(v);
    if (holds_alternative<bool>(v)) return get<bool>(v) ? "true" : "false";
    double n = get<double>(v);
    if (isfinite(n) && floor(n) == n && n >= -9e15 && n <= 9e15)
        return to_string((long long)n);
    ostringstream out;
    out << n;
    return out.str();
}

double toNumber(const Value& v) {
    if (holds_alternative<double>(v)) return get<double>(v);
    if (holds_alternative<bool>(v)) return get<bool>(v) ? 1.0 : 0.0;
    if (holds_alternative<string>(v)) {
        try {
            size_t used = 0;
            double n = stod(get<string>(v), &used);
            if (used != get<string>(v).size())
                throw runtime_error("Cannot convert string to number");
            return n;
        } catch (...) {
            throw runtime_error("Cannot convert string to number: " + get<string>(v));
        }
    }
    return 0.0;
}

bool truthy(const Value& v) {
    if (holds_alternative<monostate>(v)) return false;
    if (holds_alternative<bool>(v)) return get<bool>(v);
    if (holds_alternative<double>(v)) return get<double>(v) != 0.0;
    if (holds_alternative<string>(v)) return !get<string>(v).empty();
    return false;
}

#ifdef _WIN32
struct GraphicsState {
    HWND window = nullptr;
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HBITMAP oldBitmap = nullptr;

    int width = 800;
    int height = 600;

    bool open = false;
    bool keys[256]{};
};

static GraphicsState graphics;

wstring utf8ToWide(const string& s) {
    if (s.empty()) return L"";

    int n = MultiByteToWideChar(
        CP_UTF8, 0, s.c_str(), -1, nullptr, 0
    );

    if (n <= 0) {
        return wstring(s.begin(), s.end());
    }

    wstring out((size_t)n, L'\0');

    MultiByteToWideChar(
        CP_UTF8, 0, s.c_str(), -1, out.data(), n
    );

    out.pop_back();
    return out;
}

void destroyGraphicsBuffer() {
    if (graphics.dc) {
        if (graphics.oldBitmap) {
            SelectObject(graphics.dc, graphics.oldBitmap);
        }

        if (graphics.bitmap) {
            DeleteObject(graphics.bitmap);
        }

        DeleteDC(graphics.dc);
    }

    graphics.dc = nullptr;
    graphics.bitmap = nullptr;
    graphics.oldBitmap = nullptr;
}

LRESULT CALLBACK GraphicsWindowProc(
    HWND hwnd,
    UINT msg,
    WPARAM wp,
    LPARAM lp
) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC target = BeginPaint(hwnd, &ps);

        if (graphics.dc) {
            RECT client{};
            GetClientRect(hwnd, &client);

            int clientWidth = client.right - client.left;
            int clientHeight = client.bottom - client.top;

            if (clientWidth > 0 && clientHeight > 0) {
                SetStretchBltMode(target, HALFTONE);

                StretchBlt(
                    target,
                    0, 0,
                    clientWidth,
                    clientHeight,
                    graphics.dc,
                    0, 0,
                    graphics.width,
                    graphics.height,
                    SRCCOPY
                );
            }
        }

        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_SIZE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_KEYDOWN:
        if (wp < 256) {
            graphics.keys[wp] = true;
        }
        return 0;

    case WM_KEYUP:
        if (wp < 256) {
            graphics.keys[wp] = false;
        }
        return 0;

    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP:
        if (wp < 256) {
            graphics.keys[wp] = (msg == WM_SYSKEYDOWN);
        }
        break;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        graphics.open = false;
        graphics.window = nullptr;
        destroyGraphicsBuffer();
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

void createGraphicsWindow(int w, int h, const string& title) {
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) {
        throw runtime_error("Invalid graphics window size");
    }

    if (graphics.window) {
        DestroyWindow(graphics.window);
    }

    graphics.width = w;
    graphics.height = h;

    HINSTANCE instance = GetModuleHandleW(nullptr);

    static const wchar_t CLASS_NAME[] =
        L"FACodeGraphicsWindow";

    static bool registered = false;

    if (!registered) {
        WNDCLASSW wc{};

        wc.lpfnWndProc = GraphicsWindowProc;
        wc.hInstance = instance;
        wc.lpszClassName = CLASS_NAME;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        wc.hbrBackground =
            (HBRUSH)GetStockObject(BLACK_BRUSH);

        if (!RegisterClassW(&wc) &&
            GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            throw runtime_error(
                "Cannot register graphics window class"
            );
        }

        registered = true;
    }

    RECT r{ 0, 0, w, h };

    AdjustWindowRect(
        &r,
        WS_OVERLAPPEDWINDOW,
        FALSE
    );

    wstring wt = utf8ToWide(title);

    HWND hwnd = CreateWindowExW(
        0,
        CLASS_NAME,
        wt.c_str(),
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        r.right - r.left,
        r.bottom - r.top,
        nullptr,
        nullptr,
        instance,
        nullptr
    );

    if (!hwnd) {
        throw runtime_error("Cannot create graphics window");
    }

    graphics.window = hwnd;

    HDC wnd = GetDC(hwnd);

    graphics.dc = CreateCompatibleDC(wnd);
    graphics.bitmap = CreateCompatibleBitmap(wnd, w, h);

    ReleaseDC(hwnd, wnd);

    if (!graphics.dc || !graphics.bitmap) {
        DestroyWindow(hwnd);
        throw runtime_error(
            "Cannot create graphics back buffer"
        );
    }

    graphics.oldBitmap =
        (HBITMAP)SelectObject(graphics.dc, graphics.bitmap);

    RECT fill{ 0, 0, w, h };

    FillRect(
        graphics.dc,
        &fill,
        (HBRUSH)GetStockObject(BLACK_BRUSH)
    );

    memset(graphics.keys, 0, sizeof(graphics.keys));

    graphics.open = true;

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
}

COLORREF graphicsColor(string name) {
    transform(
        name.begin(),
        name.end(),
        name.begin(),
        [](unsigned char c) {
            return (char)tolower(c);
        }
    );

    static const unordered_map<string, COLORREF> colors = {
        {"black", RGB(0,0,0)},
        {"white", RGB(255,255,255)},
        {"red", RGB(255,0,0)},
        {"green", RGB(0,180,0)},
        {"blue", RGB(0,0,255)},
        {"yellow", RGB(255,255,0)},
        {"cyan", RGB(0,255,255)},
        {"magenta", RGB(255,0,255)},
        {"gray", RGB(128,128,128)},
        {"grey", RGB(128,128,128)},
        {"orange", RGB(255,165,0)},
        {"purple", RGB(128,0,128)},
        {"pink", RGB(255,105,180)},
        {"brown", RGB(139,69,19)},
        {"lime", RGB(0,255,0)},
        {"navy", RGB(0,0,128)}
    };

    auto it = colors.find(name);

    if (it != colors.end()) {
        return it->second;
    }

    if (name.size() == 7 && name[0] == '#') {
        try {
            return RGB(
                stoi(name.substr(1, 2), nullptr, 16),
                stoi(name.substr(3, 2), nullptr, 16),
                stoi(name.substr(5, 2), nullptr, 16)
            );
        }
        catch (...) {}
    }

    throw runtime_error("Unknown graphics color: " + name);
}

void graphicsClear(COLORREF c) {
    if (!graphics.open || !graphics.dc) {
        throw runtime_error("Graphics window is not open");
    }

    RECT r{
        0, 0,
        graphics.width,
        graphics.height
    };

    HBRUSH b = CreateSolidBrush(c);

    FillRect(graphics.dc, &r, b);

    DeleteObject(b);
}

void graphicsRect(int x, int y, int w, int h, COLORREF c) {
    if (!graphics.open || !graphics.dc) {
        throw runtime_error("Graphics window is not open");
    }

    HBRUSH b = CreateSolidBrush(c);

    HGDIOBJ ob = SelectObject(graphics.dc, b);
    HGDIOBJ op = SelectObject(
        graphics.dc,
        GetStockObject(NULL_PEN)
    );

    Rectangle(
        graphics.dc,
        x, y,
        x + w, y + h
    );

    SelectObject(graphics.dc, ob);
    SelectObject(graphics.dc, op);

    DeleteObject(b);
}

void graphicsCircle(int x, int y, int radius, COLORREF c) {
    if (!graphics.open || !graphics.dc) {
        throw runtime_error("Graphics window is not open");
    }

    if (radius < 0) {
        throw runtime_error("Circle radius cannot be negative");
    }

    HBRUSH b = CreateSolidBrush(c);

    HGDIOBJ ob = SelectObject(graphics.dc, b);
    HGDIOBJ op = SelectObject(
        graphics.dc,
        GetStockObject(NULL_PEN)
    );

    Ellipse(
        graphics.dc,
        x - radius,
        y - radius,
        x + radius,
        y + radius
    );

    SelectObject(graphics.dc, ob);
    SelectObject(graphics.dc, op);

    DeleteObject(b);
}

void graphicsLine(
    int x1, int y1,
    int x2, int y2,
    COLORREF c
) {
    if (!graphics.open || !graphics.dc) {
        throw runtime_error("Graphics window is not open");
    }

    HPEN p = CreatePen(PS_SOLID, 1, c);

    HGDIOBJ old = SelectObject(graphics.dc, p);

    MoveToEx(graphics.dc, x1, y1, nullptr);
    LineTo(graphics.dc, x2, y2);

    SelectObject(graphics.dc, old);

    DeleteObject(p);
}

// НОВАЯ ФУНКЦИЯ: вывод текста в графическое окно.
void graphicsText(
    int x,
    int y,
    const string& text,
    COLORREF color,
    int fontSize = 24
) {
    if (!graphics.open || !graphics.dc) {
        throw runtime_error("Graphics window is not open");
    }

    if (fontSize < 1 || fontSize > 300) {
        throw runtime_error("Invalid font size");
    }

    wstring wideText = utf8ToWide(text);

    HFONT font = CreateFontW(
        -fontSize,
        0,
        0,
        0,
        FW_NORMAL,
        FALSE,
        FALSE,
        FALSE,
        DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE,
        L"Arial"
    );

    if (!font) {
        throw runtime_error("Cannot create graphics font");
    }

    HGDIOBJ oldFont = SelectObject(graphics.dc, font);

    int oldMode = SetBkMode(graphics.dc, TRANSPARENT);
    COLORREF oldColor = SetTextColor(graphics.dc, color);

    TextOutW(
        graphics.dc,
        x,
        y,
        wideText.c_str(),
        (int)wideText.size()
    );

    SetTextColor(graphics.dc, oldColor);
    SetBkMode(graphics.dc, oldMode);

    SelectObject(graphics.dc, oldFont);
    DeleteObject(font);
}

void graphicsPollEvents() {
    MSG m;

    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
        if (m.message == WM_QUIT) {
            graphics.open = false;
            continue;
        }

        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

void graphicsDisplay() {
    if (graphics.open && graphics.window) {
        InvalidateRect(
            graphics.window,
            nullptr,
            FALSE
        );

        UpdateWindow(graphics.window);
    }
}

bool graphicsKeyDown(string key) {
    transform(
        key.begin(),
        key.end(),
        key.begin(),
        [](unsigned char c) {
            return (char)tolower(c);
        }
    );

    static const unordered_map<string, int> names = {
        {"space", VK_SPACE},
        {"enter", VK_RETURN},
        {"escape", VK_ESCAPE},
        {"esc", VK_ESCAPE},
        {"left", VK_LEFT},
        {"right", VK_RIGHT},
        {"up", VK_UP},
        {"down", VK_DOWN},
        {"shift", VK_SHIFT},
        {"ctrl", VK_CONTROL},
        {"alt", VK_MENU},
        {"tab", VK_TAB}
    };

    auto it = names.find(key);

    int code;

    if (it != names.end()) {
        code = it->second;
    }
    else if (key.size() == 1) {
        code = toupper((unsigned char)key[0]);
    }
    else {
        throw runtime_error("Unknown key: " + key);
    }

    return graphics.keys[code];
}
#endif

// Library manifests contain the folder name. Example: libs/art.facl -> "art"
// Public functions in a library become namespaced: public func draw() -> func art.draw()
class LibraryLoader {
    BridgeManager& bridges;
    vector<string> loaded;

    fs::path locateLibs(const fs::path& sourcePath) {
        (void)sourcePath;

        fs::path libs = executableDirectory() / "libs";

        if (!fs::exists(libs) || !fs::is_directory(libs)) {
            throw runtime_error(
                "FACode libraries directory not found: " + libs.string()
            );
        }

        return fs::weakly_canonical(libs);
    }

    // Converts public library functions into namespaced functions.
    // Example: public func draw() -> func art.draw()
    string transform(const string& source, const string& libraryName) {
        istringstream input(source);
        string line;
        string result;

        while (getline(input, line)) {
            string trimmed = trim(line);

            if (trimmed.rfind("public func ", 0) == 0) {
                size_t position = line.find("public func ");
                if (position != string::npos) {
                    line.replace(position, 12, "func " + libraryName + ".");
                }
            }

            result += line + "\n";
        }

        return result;
    }

    void load(const string& manifest, const fs::path& libs,
              string& output, vector<string>& stack, bool enableNativeBridges) {
        fs::path mf = fs::path(manifest).filename();
        if (mf != manifest || mf.extension() != ".facl")
            throw runtime_error("Invalid library manifest name: " + manifest);
        fs::path manifestPath = libs / mf;
        if (!fs::exists(manifestPath))
            throw runtime_error("Library manifest not found: " + manifest);
        string folderName = trim(readFile(manifestPath));
        if (folderName.empty() || folderName == "." || folderName == ".." ||
            folderName.find('/') != string::npos || folderName.find('\\') != string::npos)
            throw runtime_error("Invalid library folder name in " + manifest);
        fs::path libPath = fs::weakly_canonical(libs / folderName);
        if (!fs::exists(libPath) || !fs::is_directory(libPath) ||
            libPath.parent_path() != fs::weakly_canonical(libs))
            throw runtime_error("Library folder not found or invalid: " + folderName);
        string key = libPath.string();
        if (find(stack.begin(),stack.end(),key) != stack.end())
            throw runtime_error("Circular library dependency: " + folderName);
        if (find(loaded.begin(),loaded.end(),folderName) != loaded.end()) return;
        stack.push_back(key);
        vector<fs::path> files;
        for (const auto& e : fs::recursive_directory_iterator(libPath))
            if (e.is_regular_file() && e.path().extension()==".fac")
                files.push_back(e.path());
        sort(files.begin(),files.end());
        if (files.empty()) throw runtime_error("Library contains no .fac files: " + folderName);
        if (enableNativeBridges)
            bridges.loadBridge(libPath, folderName, libs.parent_path());
        for (const auto& f : files) {
            output += "\n// --- library: " + folderName + "/" + f.filename().string() + " ---\n";
            output += transform(readFile(f),folderName);
        }
        stack.pop_back();
        loaded.push_back(folderName);
        cout << "[FACode] Loaded library: " << folderName << "\n";
    }
public:
    explicit LibraryLoader(BridgeManager& manager) : bridges(manager) {}

    string process(const string& source,const fs::path& sourcePath,
                   bool enableNativeBridges = true) {
        istringstream in(source);
        string line,out;
        bool hasLib = false;
        while (getline(in,line))
            if (trim(line).rfind("#lib ",0)==0) { hasLib=true; break; }
        if (!hasLib) return source;
        fs::path libs = locateLibs(sourcePath);
        istringstream input(source);
        vector<string> stack;
        while (getline(input,line)) {
            string t=trim(line);
            if (t.rfind("#lib ",0)==0) {
                string manifest=trim(t.substr(5));
                if (manifest.size()<6 || manifest.substr(manifest.size()-5)!=".facl")
                    throw runtime_error("Invalid library directive: " + t);
                load(manifest,libs,out,stack,enableNativeBridges);
            } else out += line + "\n";
        }
        return out;
    }
};

class Lexer {
    string source;
    size_t pos=0;
    int line=1;
    char peek(size_t n=0) const { return pos+n<source.size()?source[pos+n]:'\0'; }
    char advance() { char c=peek(); if(c=='\n') ++line; if(pos<source.size())++pos; return c; }
    void whitespace() {
        for (;;) {
            while (isspace((unsigned char)peek())) advance();
            if (peek()=='/' && peek(1)=='/') {
                while(peek()!='\n' && peek()!='\0') advance();
            } else break;
        }
    }
public:
    explicit Lexer(string s):source(move(s)){}
    vector<Token> scan() {
        vector<Token> out;
        while (true) {
            whitespace();
            if (!peek()) break;
            int ln=line;
            char c=advance();
            if (isalpha((unsigned char)c) || c=='_') {
                string word(1,c);
                while (isalnum((unsigned char)peek()) || peek()=='_') word+=advance();
                // A dotted identifier is one token: library.function or object.member.
                while (peek()=='.' && (isalpha((unsigned char)peek(1)) || peek(1)=='_')) {
                    word+=advance();
                    while (isalnum((unsigned char)peek()) || peek()=='_') word+=advance();
                }
                out.push_back({word,ln});
            } else if (isdigit((unsigned char)c)) {
                string num(1,c);
                while (isdigit((unsigned char)peek())) num+=advance();
                if (peek()=='.' && isdigit((unsigned char)peek(1))) {
                    num+=advance();
                    while (isdigit((unsigned char)peek())) num+=advance();
                }
                out.push_back({num,ln});
            } else if (c=='"') {
                string s;
                while(peek()!='"' && peek()!='\0') {
                    if(peek()=='\\') {
                        advance(); char e=advance();
                        if(e=='n')s+='\n'; else if(e=='t')s+='\t';
                        else if(e=='r')s+='\r'; else s+=e;
                    } else s+=advance();
                }
                if(peek()!='"') throw runtime_error("Line "+to_string(ln)+": unterminated string");
                advance();
                out.push_back({"\""+s+"\"",ln});
            } else {
                string op(1,c);
                if ((c=='='&&peek()=='=')||(c=='!'&&peek()=='=')||
                    (c=='>'&&peek()=='=')||(c=='<'&&peek()=='=')||
                    (c=='&'&&peek()=='&')||(c=='|'&&peek()=='|')) op+=advance();
                out.push_back({op,ln});
            }
        }
        out.push_back({"<EOF>",line});
        return out;
    }
};

class Interpreter {
    BridgeManager& bridges;
    vector<Token> tokens;
    size_t pos=0;
    struct Variable { Value value; bool constant=false; };
    struct Function { vector<string> params; size_t start=0,end=0; };
    // Each function call gets its own frame. The root frame stores globals.
    // This avoids copying the complete variable table on every function call.
    vector<unordered_map<string,Variable>> scopes{
        unordered_map<string,Variable>{}
    };
    unordered_map<string,Function> funcs;
    mt19937 rng{random_device{}()};

    // Lexer always appends <EOF>, and parser positions never pass that token.
    // Returning references avoids allocating/copying token strings on every peek.
    const string& peek() const { return tokens[pos].text; }
    int line() const { return tokens[pos].line; }
    const string& advance() {
        const string& s = tokens[pos].text;
        if (pos + 1 < tokens.size()) ++pos;
        return s;
    }
    bool match(const string& s) { if(peek()==s){advance();return true;}return false; }
    void expect(const string& s) {
        if(!match(s)) throw runtime_error("Line "+to_string(line())+
            ": expected '"+s+"', got '"+peek()+"'");
    }
    void semicolons(){while(match(";")){}}
    bool hasVariable(const string& name) const {
        for (auto scope = scopes.rbegin(); scope != scopes.rend(); ++scope) {
            if (scope->find(name) != scope->end()) return true;
        }
        return false;
    }

    Value variable(const string& name) {
        for (auto scope = scopes.rbegin(); scope != scopes.rend(); ++scope) {
            auto found = scope->find(name);
            if (found != scope->end()) return found->second.value;
        }
        throw runtime_error("Unknown variable: " + name);
    }

    void assign(const string& name, Value value) {
        auto& current = scopes.back();
        auto local = current.find(name);
        if (local != current.end()) {
            if (local->second.constant)
                throw runtime_error("Cannot change fixed variable: " + name);
            local->second.value = move(value);
            return;
        }

        // Function calls historically worked on a temporary copy of all vars.
        // Shadow a parent variable in this frame to preserve that behaviour,
        // without copying unrelated variables.
        for (size_t i = scopes.size() - 1; i > 0; --i) {
            auto parent = scopes[i - 1].find(name);
            if (parent != scopes[i - 1].end()) {
                if (parent->second.constant)
                    throw runtime_error("Cannot change fixed variable: " + name);
                current.emplace(name, Variable{move(value), false});
                return;
            }
        }
        throw runtime_error("Unknown variable: " + name);
    }
    int precedence(const string& op) const {
        if(op=="or"||op=="||")return 1;
        if(op=="and"||op=="&&")return 2;
        if(op=="=="||op=="!="||op==">"||op=="<"||op==">="||op=="<=")return 3;
        if(op=="+"||op=="-")return 4;
        if(op=="*"||op=="/"||op=="%")return 5;
        return 0;
    }
    Value apply(const string& op,const Value& a,const Value& b) {
        if(op=="+") {
            if(holds_alternative<string>(a)||holds_alternative<string>(b))
                return valueToString(a)+valueToString(b);
            return toNumber(a)+toNumber(b);
        }
        if(op=="-")return toNumber(a)-toNumber(b);
        if(op=="*")return toNumber(a)*toNumber(b);
        if(op=="/"){double n=toNumber(b);if(n==0)throw runtime_error("Division by zero");return toNumber(a)/n;}
        if(op=="%"){double n=toNumber(b);if(n==0)throw runtime_error("Modulo by zero");return fmod(toNumber(a),n);}
        if(op=="==")return valueToString(a)==valueToString(b);
        if(op=="!=")return valueToString(a)!=valueToString(b);
        if(op==">")return toNumber(a)>toNumber(b);
        if(op=="<")return toNumber(a)<toNumber(b);
        if(op==">=")return toNumber(a)>=toNumber(b);
        if(op=="<=")return toNumber(a)<=toNumber(b);
        if(op=="and"||op=="&&")return truthy(a)&&truthy(b);
        if(op=="or"||op=="||")return truthy(a)||truthy(b);
        throw runtime_error("Unknown operator: "+op);
    }

    Value builtin(const string& name,const vector<Value>& a) {
        auto arg=[&](size_t i)->const Value& {
            if(i>=a.size())throw runtime_error("Missing argument for "+name);
            return a[i];
        };
        if(name=="print") {
            for(size_t i=0;i<a.size();++i){if(i)cout<<" ";cout<<valueToString(a[i]);}
            cout<<"\n";return {};
        }
        if(name=="input") {
            if(!a.empty())cout<<valueToString(a[0]);
            string s;getline(cin,s);return s;
        }
        if(name=="clear") {
#ifdef _WIN32
            system("cls");
#else
            system("clear");
#endif
            return {};
        }
        if(name=="random") {
            int x=(int)toNumber(arg(0)),y=(int)toNumber(arg(1));if(x>y)swap(x,y);
            return (double)uniform_int_distribution<int>(x,y)(rng);
        }
        if(name=="to_string")return valueToString(arg(0));
        if(name=="to_number")return toNumber(arg(0));
        if(name=="abs")return abs(toNumber(arg(0)));
        if(name=="sqrt"){double n=toNumber(arg(0));if(n<0)throw runtime_error("sqrt requires non-negative value");return sqrt(n);}
        if(name=="round")return std::round(toNumber(arg(0)));
        if(name=="floor")return std::floor(toNumber(arg(0)));
        if(name=="ceil")return std::ceil(toNumber(arg(0)));
        if(name=="upper"||name=="lower") {
            string s=valueToString(arg(0));
            transform(s.begin(),s.end(),s.begin(),[&](unsigned char c){return (char)(name=="upper"?toupper(c):tolower(c));});
            return s;
        }
        if(name=="length")return (double)valueToString(arg(0)).size();
        if(name=="contains")return valueToString(arg(0)).find(valueToString(arg(1)))!=string::npos;
        if(name=="sleep") {
            int ms=max(0,min(60000,(int)toNumber(arg(0))));
            this_thread::sleep_for(chrono::milliseconds(ms));return {};
        }
        if(name.rfind("__gfx_",0)==0) {
#ifdef _WIN32
            if(name=="__gfx_open"){createGraphicsWindow((int)toNumber(arg(0)),(int)toNumber(arg(1)),valueToString(arg(2)));return true;}
            if(name=="__gfx_close"){if(graphics.window)DestroyWindow(graphics.window);return {};}
            if(name=="__gfx_is_open"){graphicsPollEvents();return graphics.open;}
            if(name=="__gfx_poll_events"){graphicsPollEvents();return {};}
            if(name=="__gfx_clear"){graphicsClear(graphicsColor(valueToString(arg(0))));return {};}
            if(name=="__gfx_rect"){graphicsRect((int)toNumber(arg(0)),(int)toNumber(arg(1)),(int)toNumber(arg(2)),(int)toNumber(arg(3)),graphicsColor(valueToString(arg(4))));return {};}
            if(name=="__gfx_circle"){graphicsCircle((int)toNumber(arg(0)),(int)toNumber(arg(1)),(int)toNumber(arg(2)),graphicsColor(valueToString(arg(3))));return {};}
            if(name=="__gfx_line"){graphicsLine((int)toNumber(arg(0)),(int)toNumber(arg(1)),(int)toNumber(arg(2)),(int)toNumber(arg(3)),graphicsColor(valueToString(arg(4))));return {};}
            if(name=="__gfx_display"){graphicsDisplay();return {};}
            if(name=="__gfx_key_down"){graphicsPollEvents();return graphicsKeyDown(valueToString(arg(0)));}
	    if(name=="__gfx_text") {
	        graphicsText(
    	             (int)toNumber(arg(0)),
     	             (int)toNumber(arg(1)),
	             valueToString(arg(2)),
	             graphicsColor(valueToString(arg(3))),
	             a.size() > 4
	                 ? (int)toNumber(arg(4))
	                 : 24
	        );

	         return {};
	     }
            throw runtime_error("Unknown graphics function: "+name);
#else
            throw runtime_error("Graphics backend is available only on Windows");
#endif
        }
        if (bridges.has(name)) return bridges.invoke(name, a);
        throw runtime_error("Unknown function: "+name);
    }

    Value call(const string& name, vector<Value> args) {
        auto it = funcs.find(name);
        if (it == funcs.end()) return builtin(name, args);

        const Function& fn = it->second;
        if (args.size() != fn.params.size())
            throw runtime_error("Function '" + name + "' expects " +
                to_string(fn.params.size()) + " argument(s)");

        scopes.emplace_back();
        for (size_t i = 0; i < args.size(); ++i)
            scopes.back().emplace(fn.params[i], Variable{move(args[i]), false});

        Value result;
        try {
            execute(fn.start, fn.end);
        }
        catch (const ReturnException& r) {
            result = r.value;
        }
        catch (...) {
            scopes.pop_back();
            throw;
        }
        scopes.pop_back();
        return result;
    }

    Value expression(int minPrec=1) {
        Value left=unary();
        for(;;) {
            string op=peek();int p=precedence(op);
            if(p<minPrec||p==0)break;
            advance();
            Value right=expression(p+1);
            left=apply(op,left,right);
        }
        return left;
    }
    Value unary() {
        if(match("!"))return !truthy(unary());
        if(match("not"))return !truthy(unary());
        if(match("-"))return -toNumber(unary());
        if(match("+"))return toNumber(unary());
        return primary();
    }
    Value primary() {
        if(match("(")){Value v=expression();expect(")");return v;}
        string t=advance();
        if(t=="true")return true;
        if(t=="false")return false;
        if(t=="null")return {};
        if(t.size()>=2&&t.front()=='"')return t.substr(1,t.size()-2);
        if(!t.empty()&&isdigit((unsigned char)t[0]))return stod(t);
        if(t=="<EOF>")throw runtime_error("Unexpected end of expression");
        if(match("(")) {
            vector<Value> args;
            if(peek()!=")")do{args.push_back(expression());}while(match(","));
            expect(")");
            return call(t,move(args));
        }
        return variable(t);
    }

    pair<size_t,size_t> readBlock() {
        expect("{");
        size_t start=pos;
        int depth=1;
        while(depth>0&&peek()!="<EOF>") {
            if(match("{"))++depth;
            else if(match("}"))--depth;
            else advance();
        }
        if(depth!=0)throw runtime_error("Line "+to_string(line())+": missing '}'");
        return {start,pos-1};
    }

    void captureFunctions() {
        size_t saved=pos;pos=0;
        while(peek()!="<EOF>") {
            if(match("import")){if(peek()!="<EOF>")advance();continue;}
            if(match("func")) {
                string name=advance();
                Function fn;
                expect("(");
                if(peek()!=")") {
                    do {
                        fn.params.push_back(advance());
                        if(match(":"))advance(); // type annotation
                    } while(match(","));
                }
                expect(")");
                if(match(":"))advance(); // optional return type
                auto block=readBlock();
                fn.start=block.first;fn.end=block.second;
                if(funcs.count(name))throw runtime_error("Function already exists: "+name);
                funcs[name]=move(fn);
            } else advance();
        }
        pos=saved;
    }

    void execute(size_t start,size_t end) {
        size_t saved=pos;
        pos=start;
        try {
            while(pos<end) {
                size_t before=pos;
                statement();
                semicolons();
                if(pos==before)advance();
            }
        } catch(...) {pos=saved;throw;}
        pos=saved;
    }

    void statement() {
        semicolons();
        if(peek()=="<EOF>"||peek()=="}")return;
        if(match("import")){if(peek()!="<EOF>")advance();return;}

        if(match("fixed")||match("mutable")||match("custom")) {
            string kind=tokens[pos-1].text;
            string name=advance();
            string type;
            if(match(":"))type=advance();
            Value v;
            if(match("="))v=expression();
            if(hasVariable(name))throw runtime_error("Variable already exists: "+name);
            if(type=="string"&&!holds_alternative<string>(v))v=valueToString(v);
            if((type=="int32"||type=="int64"||type=="float"||type=="double")&&!holds_alternative<monostate>(v))
                v=toNumber(v);
            if(type=="bool"&&!holds_alternative<monostate>(v))v=truthy(v);
            scopes.back()[name]={move(v),kind=="fixed"};
            return;
        }

        if(match("if")) {
            Value cond=expression();
            auto yes=readBlock();
            size_t afterYes=pos;
            size_t elseStart=0,elseEnd=0;bool hasElse=false;
            if(match("else")){auto no=readBlock();elseStart=no.first;elseEnd=no.second;hasElse=true;}
            if(truthy(cond))execute(yes.first,yes.second);
            else if(hasElse)execute(elseStart,elseEnd);
            (void)afterYes;
            return;
        }

        if(match("while")) {
            const size_t condStart = pos;
            Value cond = expression();
            const size_t condEnd = pos;
            const auto body = readBlock();
            const size_t afterBody = pos;
            int iterations = 0;

            while (truthy(cond)) {
                if (++iterations > 100000)
                    throw runtime_error("Loop iteration limit exceeded");

                execute(body.first, body.second);

                // Re-evaluate the original condition in-place. No token vector
                // allocation, copying, moving, or temporary EOF token is needed.
                pos = condStart;
                try {
                    cond = expression();
                    if (pos != condEnd)
                        throw runtime_error("Invalid while condition");
                }
                catch (...) {
                    pos = afterBody;
                    throw;
                }
                pos = afterBody;
            }
            return;
        }

        if(match("return")) {
            Value v;
            if(peek()!="}"&&peek()!="<EOF>"&&peek()!=";")v=expression();
            throw ReturnException(move(v));
        }
        if(match("break")||match("continue"))
            throw runtime_error("break/continue are not implemented in this runtime");

        // Assignment: identifiers, including dotted library/object names, are single lexer tokens.
        if(pos+1<tokens.size() && tokens[pos+1].text=="=") {
            string name=advance();advance();assign(name,expression());return;
        }
        expression();
    }

public:
    Interpreter(vector<Token> t, BridgeManager& manager)
        : bridges(manager), tokens(move(t)) {}
    void run() {
        captureFunctions();
        auto it=funcs.find("main");
        if(it==funcs.end())throw runtime_error("Entry function 'main' not found");
        execute(it->second.start,it->second.end);
    }
};

// -----------------------------------------------------------------------------
// Built-in library package manager.
// Package layout (at ZIP root): Name.facl containing "Name", and Name/**/*.fac.
// Native C++ bridges are deliberately excluded from downloaded packages.
// -----------------------------------------------------------------------------
fs::path installedLibsDirectory() {
    return executableDirectory() / "libs";
}

bool validLibraryName(const string& name) {
    if (name.empty() || !(isalpha((unsigned char)name[0]) || name[0] == '_'))
        return false;
    for (unsigned char c : name)
        if (!(isalnum(c) || c == '_')) return false;
    return true;
}

void listLibraries() {
    fs::path dir = installedLibsDirectory();
    cout << "Installed FACode libraries (" << dir.string() << "):\n";
    if (!fs::exists(dir)) { cout << "  (none)\n"; return; }
    bool any = false;
    for (const auto& e : fs::directory_iterator(dir)) {
        if (!e.is_regular_file() || e.path().extension() != ".facl") continue;
        string name = e.path().stem().string();
        string folder = trim(readFile(e.path()));
        if (validLibraryName(name) && folder == name &&
            fs::is_directory(dir / name)) {
            cout << "  " << name << "\n";
            any = true;
        }
    }
    if (!any) cout << "  (none)\n";
}

#ifdef _WIN32
wstring psQuote(const wstring& value) {
    wstring out = L"'";
    for (wchar_t c : value) {
        if (c == L'\'') out += L"''";
        else out += c;
    }
    out += L"'";
    return out;
}

string base64Utf16(const wstring& value) {
    const BYTE* bytes = reinterpret_cast<const BYTE*>(value.data());
    DWORD needed = 0;
    if (!CryptBinaryToStringW(bytes, (DWORD)(value.size() * sizeof(wchar_t)),
        CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &needed))
        throw runtime_error("Cannot encode PowerShell command");
    wstring wideOut(needed, L'\0');
    if (!CryptBinaryToStringW(bytes, (DWORD)(value.size() * sizeof(wchar_t)),
        CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, wideOut.data(), &needed))
        throw runtime_error("Cannot encode PowerShell command");
    while (!wideOut.empty() && wideOut.back() == L'\0')
    wideOut.pop_back();

string result;
result.reserve(wideOut.size());

for (wchar_t ch : wideOut) {
    if (ch > 0x7F)
        throw runtime_error("Unexpected non-ASCII character in Base64");
    result.push_back(static_cast<char>(ch));
}

return result;
}

int runPowerShell(const wstring& script) {
    string encoded = base64Utf16(script);
    wstring encodedWide(encoded.begin(), encoded.end());
    wstring command = L"powershell.exe -NoLogo -NoProfile -NonInteractive "
        L"-ExecutionPolicy Bypass -EncodedCommand " + encodedWide;
    // Build the command line without passing user text through a shell parser.
    vector<wchar_t> mutableCommand(command.begin(), command.end());
    mutableCommand.push_back(L'\0');
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(nullptr, mutableCommand.data(), nullptr, nullptr, FALSE,
        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process))
        throw runtime_error("Cannot start PowerShell for HTTPS library download");
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return (int)code;
}
#endif

void manageLibrary(const string& action, const string& argument) {
    fs::path libs = installedLibsDirectory();
    fs::create_directories(libs);

    if (action == "uninstall" || action == "remove" || action == "del") {
        if (!validLibraryName(argument))
            throw runtime_error("Invalid library name: " + argument);
        fs::path manifest = libs / (argument + ".facl");
        fs::path folder = libs / argument;
        if (!fs::exists(manifest) || !fs::is_regular_file(manifest) ||
            trim(readFile(manifest)) != argument ||
            !fs::exists(folder) || !fs::is_directory(folder))
            throw runtime_error("Library is not installed or its manifest is invalid: " + argument);
        fs::remove_all(folder);
        fs::remove(manifest);
        cout << "[FACode] Uninstalled library: " << argument << "\n";
        return;
    }

    if (action != "install" && action != "update" && action != "upgrade" &&
        action != "dw" && action != "download")
        throw runtime_error("Unknown library action: " + action);
    if (argument.rfind("https://", 0) != 0 ||
        argument.find_first_of("\r\n\t") != string::npos)
        throw runtime_error("Library package must be an HTTPS ZIP URL");

#ifndef _WIN32
    (void)libs;
    throw runtime_error("Online library installation is currently supported on Windows only");
#else
    const bool update = action == "update" || action == "upgrade";
    fs::path temp = fs::temp_directory_path() /
        ("facode-lib-" + to_string(chrono::steady_clock::now().time_since_epoch().count()));
    fs::path zip = temp / "package.zip";
    fs::path extracted = temp / "package";
    fs::create_directories(extracted);
    try {
        string escaped = argument;
        // PowerShell single-quoted string escaping.
        string quotedUrl;
        for (char c : escaped) { if (c == '\'') quotedUrl += "''"; else quotedUrl += c; }
        wstring script = L"$ErrorActionPreference='Stop'; "
            L"[Net.ServicePointManager]::SecurityProtocol=[Net.SecurityProtocolType]::Tls12; "
            L"Invoke-WebRequest -UseBasicParsing -Uri '" + utf8ToWide(quotedUrl) +
            L"' -OutFile " + psQuote(zip.wstring()) + L"; "
            L"Expand-Archive -LiteralPath " + psQuote(zip.wstring()) +
            L" -DestinationPath " + psQuote(extracted.wstring()) + L" -Force";
        if (runPowerShell(script) != 0 || !fs::exists(zip))
            throw runtime_error("Download or ZIP extraction failed");

        if (fs::file_size(zip) > 64ull * 1024ull * 1024ull)
            throw runtime_error("Library ZIP is too large (maximum 64 MiB)");
        vector<fs::path> manifests;
        size_t rootEntries = 0;
        for (const auto& e : fs::directory_iterator(extracted)) {
            ++rootEntries;
            if (e.is_regular_file() && e.path().extension() == ".facl")
                manifests.push_back(e.path());
        }
        if (manifests.size() != 1 || rootEntries != 2)
            throw runtime_error("ZIP root must contain exactly one .facl manifest and one library folder");

        string name = manifests.front().stem().string();
        if (!validLibraryName(name))
            throw runtime_error("Invalid library name in ZIP manifest");
        if (trim(readFile(manifests.front())) != name)
            throw runtime_error("Manifest content must exactly match its library folder name");

        fs::path packageFolder = extracted / name;
        if (!fs::exists(packageFolder) || !fs::is_directory(packageFolder))
            throw runtime_error("ZIP must contain a folder matching the .facl manifest");

        size_t sourceCount = 0;
        uintmax_t packageBytes = 0;
        for (const auto& e : fs::recursive_directory_iterator(packageFolder)) {
            auto status = e.symlink_status();
            if (fs::is_symlink(status))
                throw runtime_error("Library package contains a symbolic link");
            if (e.is_directory()) continue;
            if (!e.is_regular_file() || e.path().extension() != ".fac")
                throw runtime_error("Downloaded libraries may contain only .fac source files; native bridges are not accepted");
            packageBytes += e.file_size();
            if (packageBytes > 64ull * 1024ull * 1024ull)
                throw runtime_error("Extracted library is too large (maximum 64 MiB)");
            ++sourceCount;
        }
        if (sourceCount == 0)
            throw runtime_error("Library package contains no .fac files");

        fs::path destination = libs / name;
        fs::path destinationManifest = libs / (name + ".facl");
        bool exists = fs::exists(destination) || fs::exists(destinationManifest);
        if (update && !exists)
            throw runtime_error("Cannot update: library is not installed: " + name);
        if (!update && exists)
            throw runtime_error("Library already exists; use 'facode lib update <HTTPS ZIP URL>'");
        if (exists && (!fs::is_directory(destination) || !fs::is_regular_file(destinationManifest) ||
            trim(readFile(destinationManifest)) != name))
            throw runtime_error("Existing library files are inconsistent; refusing to overwrite them");

        // Stage inside libs so final renames stay on the same volume.
        fs::path stage = libs / (".facode-stage-" + name);
        fs::path backup = libs / (".facode-backup-" + name);
        fs::remove_all(stage);
        fs::remove_all(backup);
        fs::copy(packageFolder, stage, fs::copy_options::recursive);
        fs::path stagedManifest = libs / (".facode-stage-" + name + ".facl");
        fs::copy_file(manifests.front(), stagedManifest, fs::copy_options::overwrite_existing);
        bool backedFolder = false, backedManifest = false;
        try {
            if (exists) {
                fs::rename(destination, backup); backedFolder = true;
                fs::rename(destinationManifest, backup.string() + ".facl"); backedManifest = true;
            }
            fs::rename(stage, destination);
            fs::rename(stagedManifest, destinationManifest);
        } catch (...) {
            fs::remove_all(destination);
            fs::remove(destinationManifest);
            if (backedFolder && fs::exists(backup)) fs::rename(backup, destination);
            if (backedManifest && fs::exists(backup.string() + ".facl"))
                fs::rename(backup.string() + ".facl", destinationManifest);
            throw;
        }
        fs::remove_all(backup);
        fs::remove_all(temp);
        cout << "[FACode] " << (update ? "Updated" : "Installed")
             << " library: " << name << "\n";
    } catch (...) {
        fs::remove_all(temp);
        throw;
    }
#endif
}

void showHelp() {
    cout << "FACode Runtime 2.3\n\n"
         << "Usage:\n"
         << "  facode run <file.fac>\n"
         << "  facode tokens <file.fac>\n"
         << "  facode preprocess <file.fac>\n"
         << "  facode lib list\n"
         << "  facode lib install <https://...zip>\n"
         << "  facode lib update <https://...zip>\n"
         << "  facode lib uninstall <name>\n"
         << "  facode version\n"
         << "  facode help\n";
}

int main(int argc,char* argv[]) {
    try {
        if(argc<2){showHelp();return 0;}
        string cmd=argv[1];
        if(cmd=="help"){showHelp();return 0;}
        if(cmd=="version"){cout<<"FACode Runtime 2.3\n";return 0;}
        if(cmd=="lib") {
            if(argc>=3) {
                string action=argv[2];
                if(action=="list"){listLibraries();return 0;}
                if(argc>=4){manageLibrary(action,argv[3]);return 0;}
            }
            cout << "Usage: facode lib list | install <https://...zip> | update <https://...zip> | uninstall <name>\n";
            return 1;
        }
        if(argc<3){cerr<<"Error: file path is required.\n";return 1;}
        fs::path path=fs::absolute(argv[2]);
        string source=readFile(path);
        if(cmd=="tokens") {
            Lexer lex(source);
            for(const auto& t:lex.scan())cout<<t.line<<"  "<<t.text<<"\n";
            return 0;
        }
        if(cmd=="run"||cmd=="preprocess") {
            BridgeManager bridges;
            LibraryLoader loader(bridges);
            source=loader.process(source,path,cmd=="run");
            if(cmd=="preprocess"){cout<<source;return 0;}
            Lexer lex(source);
            Interpreter vm(lex.scan(),bridges);
            vm.run();
            return 0;
        }
        cerr<<"Unknown command: "<<cmd<<"\n";
        showHelp();
        return 1;
    } catch(const ReturnException& r) {
        cout<<valueToString(r.value)<<"\n";return 0;
    } catch(const exception& e) {
        cerr<<"\nFACode runtime error: "<<e.what()<<"\n";return 1;
    }
}
