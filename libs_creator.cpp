#include "libs_creator.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cwctype>
#include <iomanip>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

namespace FACodeLC {

// ============================================================
// CONSOLE UI
// ============================================================

namespace UI {
    constexpr const char* reset   = "\x1b[0m";
    constexpr const char* cyan    = "\x1b[96m";
    constexpr const char* blue    = "\x1b[94m";
    constexpr const char* purple  = "\x1b[95m";
    constexpr const char* green   = "\x1b[92m";
    constexpr const char* yellow  = "\x1b[93m";
    constexpr const char* red     = "\x1b[91m";
    constexpr const char* gray    = "\x1b[90m";
    constexpr const char* bold    = "\x1b[1m";

    void enable() {
#ifdef _WIN32
        // The interactive command parser reads UTF-8 paths from std::cin.
        // Set both code pages before any console input/output takes place.
        SetConsoleCP(CP_UTF8);
        SetConsoleOutputCP(CP_UTF8);

        HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
        if (out != INVALID_HANDLE_VALUE && out != nullptr) {
            DWORD mode = 0;
            if (GetConsoleMode(out, &mode))
                SetConsoleMode(out, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
        }
#endif
    }
}

// ============================================================
// PATHS
// ============================================================

fs::path executableDirectory() {
#ifdef _WIN32
    wchar_t buffer[32768]{};
    DWORD length = GetModuleFileNameW(nullptr, buffer,
        static_cast<DWORD>(std::size(buffer)));
    if (length > 0 && length < std::size(buffer))
        return fs::path(buffer).parent_path();
#endif
    std::error_code ec;
    fs::path current = fs::current_path(ec);
    return ec ? fs::path(".") : current;
}

fs::path projectDirectory() { return executableDirectory(); }
fs::path librariesDirectory() { return projectDirectory() / "libs"; }
fs::path libraryDirectory(const std::string& name) { return librariesDirectory() / name; }
fs::path manifestPath(const std::string& name) { return librariesDirectory() / (name + ".facl"); }
fs::path cacheDirectory() { return librariesDirectory() / ".facode_cache"; }

// ============================================================
// VISUAL STUDIO CONFIGURATION
// ============================================================

fs::path visualStudioConfigPath() {
    return projectDirectory() / "fac_lc_vs_path.txt";
}

bool pathComponentEquals(const fs::path& component, const wchar_t* expected) {
#ifdef _WIN32
    return _wcsicmp(component.c_str(), expected) == 0;
#else
    std::wstring actual = component.wstring();
    std::wstring wanted(expected);
    std::transform(actual.begin(), actual.end(), actual.begin(),
        [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    std::transform(wanted.begin(), wanted.end(), wanted.begin(),
        [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return actual == wanted;
#endif
}

// Accept a Visual Studio root, Common7\Tools folder, or exact VsDevCmd.bat path.
fs::path normalizeVisualStudioRoot(const fs::path& input) {
    if (input.empty()) return {};

    std::error_code ec;
    fs::path candidate = fs::absolute(input, ec);
    if (ec) candidate = input;
    candidate = candidate.lexically_normal();

    // If the user supplied the batch file itself, walk back to the VS root.
    if (pathComponentEquals(candidate.filename(), L"VsDevCmd.bat"))
        return candidate.parent_path().parent_path().parent_path();

    // Also accept the Common7\Tools directory itself.
    if (pathComponentEquals(candidate.filename(), L"Tools") &&
        pathComponentEquals(candidate.parent_path().filename(), L"Common7"))
        return candidate.parent_path().parent_path();

    return candidate;
}

fs::path pathFromUtf8(const std::string& value) {
    std::u8string encoded;
    encoded.reserve(value.size());
    for (unsigned char byte : value)
        encoded.push_back(static_cast<char8_t>(byte));
    return fs::path(encoded);
}

fs::path visualStudioPath() {
    std::ifstream file(visualStudioConfigPath(), std::ios::binary);
    if (!file) return {};

    std::string utf8;
    std::getline(file, utf8);
    if (utf8.empty()) return {};

    // C++20 filesystem supports UTF-8 path construction through u8path.
    return pathFromUtf8(utf8);
}

fs::path visualStudioDevCmd() {
    const fs::path root = visualStudioPath();
    return root.empty() ? fs::path{} : root / "Common7" / "Tools" / "VsDevCmd.bat";
}

int setVisualStudioPath(const fs::path& input) {
#ifdef _WIN32
    const fs::path root = normalizeVisualStudioRoot(input);
    const fs::path devCmd = root / "Common7" / "Tools" / "VsDevCmd.bat";

    std::error_code pathError;
    const bool found = fs::exists(devCmd, pathError) &&
                       fs::is_regular_file(devCmd, pathError);
    if (!found) {
        printError("VsDevCmd.bat was not found at the expected location.");
        std::wcerr << L"  Input:    " << input.wstring() << L'\n'
                   << L"  Checked:  " << devCmd.wstring() << L'\n';
        printInfo("Pass the Visual Studio root, the Common7\\Tools folder, or VsDevCmd.bat itself.");
        printInfo("The console now reads paths using UTF-8.");
        return 1;
    }

    std::ofstream file(visualStudioConfigPath(), std::ios::binary | std::ios::trunc);
    if (!file) {
        printError("Could not save Visual Studio configuration.");
        return 1;
    }

    const auto encoded = root.u8string();
    file.write(reinterpret_cast<const char*>(encoded.data()),
        static_cast<std::streamsize>(encoded.size()));
    file.put('\n');
    file.close();

    printSuccess("Visual Studio location saved.");
    std::wcout << L"  Installation: " << root.wstring() << L'\n'
               << L"  Developer cmd: " << devCmd.wstring() << L'\n';
    return 0;
#else
    (void)input;
    printError("Visual Studio configuration is available only on Windows.");
    return 1;
#endif
}

int testVisualStudio() {
    const fs::path root = visualStudioPath();
    const fs::path devCmd = visualStudioDevCmd();
    if (root.empty()) {
        printError("Visual Studio is not configured. Use: vs set <path>");
        return 1;
    }

    bool ok = true;
    auto check = [&ok](bool condition, const std::string& label) {
        if (condition) printSuccess(label);
        else { printError(label); ok = false; }
    };

    check(fs::exists(root) && fs::is_directory(root), "Installation directory exists.");
    check(fs::exists(devCmd) && fs::is_regular_file(devCmd), "VsDevCmd.bat exists.");

    if (ok) {
        std::wcout << L"  Root: " << root.wstring() << L'\n'
                   << L"  Cmd:  " << devCmd.wstring() << L'\n';
        printSuccess("Visual Studio configuration is ready.");
        return 0;
    }

    std::wcerr << L"  Configured root: " << root.wstring() << L'\n'
               << L"  Expected file:   " << devCmd.wstring() << L'\n';
    return 1;
}

int showVisualStudioInfo() {
    const fs::path root = visualStudioPath();
    if (root.empty()) {
        printInfo("Visual Studio is not configured yet.");
        return 1;
    }
    const fs::path devCmd = visualStudioDevCmd();
    std::wcout << L"\n  Visual Studio root: " << root.wstring() << L'\n'
               << L"  VsDevCmd.bat:       " << devCmd.wstring() << L'\n'
               << L"  Status:             "
               << ((fs::exists(devCmd)) ? L"available" : L"missing") << L"\n\n";
    return fs::exists(devCmd) ? 0 : 1;
}

// ============================================================
// OUTPUT / BRANDING
// ============================================================

void printHeader() {
    using namespace UI;
    std::cout
        << "\n"
        << purple << bold << "      _________   ________   _________  _________\n"
        << cyan   << bold << "     /  ______/  /  _____/  /  ____  / /  ____  /\n"
        << blue   << bold << "    /  /____    /  /____   /  /   / / /  /   / /\n"
        << cyan   << bold << "   /____   /   /  _____/  /  /___/ / /  /___/ /\n"
        << purple << bold << "  _____/  /   /  /_____  /  ______/ /  ______/\n"
        << cyan   << bold << " /_______/   /________/ /__/       /__/\n"
        << reset << "\n"
        << gray << "  +----------------------------------------------------------------+\n" << reset
        << bold << cyan << "  |  FACODE LIBRARY CONSTRUCTOR  " << reset
        << bold << purple << "                              v" << VERSION << "  " << reset << "|\n"
        << gray << "  +----------------------------------------------------------------+\n" << reset
        << "  " << green << "● " << reset << "Native Bridge Toolkit  "
        << blue << "● " << reset << "Library Workspace  "
        << purple << "● " << reset << "MSVC Build System\n\n";
}

void printError(const std::string& message) {
    std::cerr << UI::red << UI::bold << "  [ERROR] " << UI::reset << message << '\n';
}

void printSuccess(const std::string& message) {
    std::cout << UI::green << UI::bold << "  [OK]    " << UI::reset << message << '\n';
}

void printInfo(const std::string& message) {
    std::cout << UI::cyan << "  [INFO]  " << UI::reset << message << '\n';
}

void printHelp() {
    using namespace UI;
    std::cout
        << bold << cyan << "  LIBRARY COMMANDS\n" << reset
        << "    create <name>                 Create a library skeleton\n"
        << "    build <name>                  Compile its native Bridge DLL\n"
        << "    test <name>                   Validate the library structure\n"
        << "    info <name>                   Show library information\n"
        << "    clean <name>                  Remove its compiled Bridge DLL\n"
        << "    add-function <lib> <func>     Prepare a function entry\n\n"
        << bold << purple << "  VISUAL STUDIO\n" << reset
        << "    vs set <path>                 Save Visual Studio location\n"
        << "    vs test                       Check Visual Studio setup\n"
        << "    vs info                       Show saved location\n\n"
        << bold << purple << "  GENERAL\n" << reset
        << "    help                          Show this help\n"
        << "    version                       Show version\n"
        << "    clear                         Clear the console\n"
        << "    exit                          Close interactive mode\n\n"
        << gray << "  Tip: paths containing spaces should be wrapped in quotes.\n" << reset;
}

// ============================================================
// VALIDATION / DIRECTORY SETUP
// ============================================================

bool validName(const std::string& name) {
    if (name.empty()) return false;
    const unsigned char first = static_cast<unsigned char>(name.front());
    if (!std::isalpha(first) && name.front() != '_') return false;
    for (unsigned char c : name)
        if (!std::isalnum(c) && c != '_') return false;
    return true;
}

bool ensureLibrariesDirectory() {
    std::error_code ec;
    fs::create_directories(librariesDirectory(), ec);
    if (ec) {
        printError("Could not create libs directory: " + ec.message());
        return false;
    }
    return true;
}

// ============================================================
// CREATE LIBRARY
// ============================================================

int createLibrary(const std::string& name) {
    if (!validName(name)) {
        printError("Invalid library name. Use letters, digits and underscore; first character must be a letter or underscore.");
        return 1;
    }
    if (!ensureLibrariesDirectory()) return 1;

    const fs::path folder = libraryDirectory(name);
    const fs::path manifest = manifestPath(name);
    if (fs::exists(folder) || fs::exists(manifest)) {
        printError("Library already exists: " + name);
        return 1;
    }

    std::error_code ec;
    fs::create_directories(folder, ec);
    if (ec) {
        printError("Could not create library folder: " + ec.message());
        return 1;
    }

    {
        std::ofstream file(manifest);
        if (!file) { printError("Could not create .facl manifest."); return 1; }
        file << name << '\n';
    }
    {
        std::ofstream file(folder / (name + ".fac"));
        if (!file) { printError("Could not create main .fac file."); return 1; }
        file << "// " << name << " library\n"
             << "// Created by FACode Library Constructor\n\n";
    }
    {
        std::ofstream file(folder / "core_bridge.cpp");
        if (!file) { printError("Could not create core_bridge.cpp."); return 1; }
        file << "// " << name << " Native Bridge\n"
             << "// Generated by FACode Library Constructor\n"
             << "// Implement native functions here using facode_bridge.h.\n\n"
             << "#include <iostream>\n"
             << "#include <string>\n"
             << "#include \"facode_bridge.h\"\n\n"
             << "// TODO: implement and export facode_bridge_init.\n";
    }
    {
        std::ofstream file(folder / "functions.json");
        if (!file) { printError("Could not create functions.json."); return 1; }
        file << "{\n  \"library\": \"" << name
             << "\",\n  \"version\": \"0.1.0\",\n  \"functions\": []\n}\n";
    }

    printSuccess("Library '" + name + "' created.");
    std::cout << UI::gray
        << "\n  libs/\n"
        << "  |-- " << name << ".facl\n"
        << "  `-- " << name << "/\n"
        << "      |-- " << name << ".fac\n"
        << "      |-- core_bridge.cpp\n"
        << "      `-- functions.json\n"
        << UI::reset << '\n';
    printInfo("The Bridge source is a starter template; it still needs facode_bridge_init implementation.");
    return 0;
}

// ============================================================
// LIBRARY INFO / TEST / CLEAN
// ============================================================

int libraryInfo(const std::string& name) {
    if (!validName(name)) { printError("Invalid library name."); return 1; }
    const fs::path folder = libraryDirectory(name);
    const fs::path manifest = manifestPath(name);
    if (!fs::exists(folder) || !fs::exists(manifest)) {
        printError("Library not found: " + name);
        return 1;
    }

    std::size_t facFiles = 0;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        if (it->is_regular_file() && it->path().extension() == ".fac") ++facFiles;

    std::cout << UI::cyan << UI::bold << "\n  LIBRARY: " << UI::reset << name << '\n'
              << "  Folder:       " << folder.string() << '\n'
              << "  Manifest:     " << manifest.string() << '\n'
              << "  FACode files: " << facFiles << '\n'
              << "  Bridge src:   " << (fs::exists(folder / "core_bridge.cpp") ? "present" : "missing") << '\n'
              << "  Bridge DLL:   " << (fs::exists(cacheDirectory() / (name + "_bridge.dll")) ? "built" : "not built") << "\n\n";
    return 0;
}

int testLibrary(const std::string& name) {
    if (!validName(name)) { printError("Invalid library name."); return 1; }
    const fs::path folder = libraryDirectory(name);
    const fs::path manifest = manifestPath(name);
    bool ok = true;
    printInfo("Checking library: " + name);

    auto check = [&ok](bool condition, const std::string& label) {
        if (condition) printSuccess(label);
        else { printError(label); ok = false; }
    };

    check(fs::exists(folder) && fs::is_directory(folder), "Library folder exists.");
    check(fs::exists(manifest), "Manifest exists.");
    if (fs::exists(folder)) {
        check(fs::exists(folder / (name + ".fac")), "Main FACode source exists.");
        if (fs::exists(folder / "core_bridge.cpp")) printSuccess("Native Bridge source exists.");
        else printInfo("Native Bridge source is missing (optional for FACode-only libraries).");
        if (fs::exists(folder / "functions.json")) printSuccess("Function manifest exists.");
        else printInfo("functions.json is missing.");
    }
    if (ok) printSuccess("Library structure is valid.");
    else printError("Library validation failed.");
    return ok ? 0 : 1;
}

int cleanLibrary(const std::string& name) {
    if (!validName(name)) { printError("Invalid library name."); return 1; }
    const fs::path dll = cacheDirectory() / (name + "_bridge.dll");
    if (!fs::exists(dll)) { printInfo("No compiled Bridge DLL found."); return 0; }
    std::error_code ec;
    fs::remove(dll, ec);
    if (ec) { printError("Could not remove DLL: " + ec.message()); return 1; }
    printSuccess("Compiled Bridge DLL removed.");
    return 0;
}

// ============================================================
// ADD FUNCTION (GENERATOR PLACEHOLDER)
// ============================================================

int addFunction(const std::string& library, const std::string& function) {
    if (!validName(library) || !validName(function)) {
        printError("Invalid library or function name.");
        return 1;
    }
    const fs::path folder = libraryDirectory(library);
    if (!fs::exists(folder) || !fs::exists(folder / "functions.json")) {
        printError("Library not found or functions.json is missing.");
        return 1;
    }
    printInfo("Function generator is not implemented yet.");
    std::cout << "  Requested: " << library << '.' << function << "\n"
              << "  Planned generator output:\n"
              << "    - function signature and argument types\n"
              << "    - native C++ implementation\n"
              << "    - FACode wrapper\n"
              << "    - functions.json entry\n";
    return 0;
}

// ============================================================
// BUILD NATIVE BRIDGE
// ============================================================

int buildLibrary(const std::string& name) {
    if (!validName(name)) { printError("Invalid library name."); return 1; }
    const fs::path folder = libraryDirectory(name);
    const fs::path source = folder / "core_bridge.cpp";
    const fs::path sdk = projectDirectory() / "include" / "facode_bridge.h";

    if (!fs::exists(folder)) { printError("Library folder not found."); return 1; }
    if (!fs::exists(source)) { printError("core_bridge.cpp is missing."); return 1; }
    if (!fs::exists(sdk)) { printError("include/facode_bridge.h is missing."); return 1; }

#ifndef _WIN32
    printError("Native Bridge compilation currently requires Windows and MSVC.");
    return 1;
#else
    const fs::path devCmd = visualStudioDevCmd();
    if (devCmd.empty() || !fs::exists(devCmd)) {
	printError("Visual Studio is not configured. Use 'vs set <path>' to specify its installation directory.");
        return 1;
    }

    std::error_code ec;
    fs::create_directories(cacheDirectory(), ec);
    if (ec) { printError("Could not create build cache: " + ec.message()); return 1; }

    const fs::path output = cacheDirectory() / (name + "_bridge.dll");
    std::wstring command = L"call \"" + devCmd.wstring() +
        L"\" -arch=x64 -host_arch=x64 && cl.exe /nologo /std:c++20 /EHsc /W4 /LD /utf-8 /I \"" +
        (projectDirectory() / "include").wstring() + L"\" \"" + source.wstring() +
        L"\" /link /OUT:\"" + output.wstring() + L"\"";

    printInfo("Activating the Visual Studio x64 environment...");
    printInfo("Compiling: " + source.string());
    const int result = _wsystem(command.c_str());
    if (result != 0) {
        printError("MSVC compilation failed. Review the compiler output above.");
        return result;
    }
    if (!fs::exists(output)) {
        printError("Compiler returned success, but the DLL was not found.");
        return 1;
    }
    printSuccess("Bridge DLL built: " + output.string());
    printInfo("A successful DLL build does not guarantee runtime registration; the Bridge must export facode_bridge_init.");
    return 0;
#endif
}

// ============================================================
// COMMAND PARSER
// ============================================================

// Read interactive input as UTF-16 directly from the Windows console.
// std::getline(std::cin, ...) uses the active CRT locale/code page and can
// corrupt non-ASCII paths even when SetConsoleCP(CP_UTF8) was called.
bool readCommandLine(std::string& line) {
#ifdef _WIN32
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    if (input != INVALID_HANDLE_VALUE && input != nullptr && GetConsoleMode(input, &mode)) {
        std::wstring wide;
        for (;;) {
            wchar_t ch = L'\0';
            DWORD read = 0;
            if (!ReadConsoleW(input, &ch, 1, &read, nullptr) || read == 0)
                return false;
            if (ch == L'\r' || ch == L'\n') break;
            if (ch == L'\n') break;
            if (ch == L'\b') {
                if (!wide.empty()) wide.pop_back();
                continue;
            }
            wide.push_back(ch);
        }

        if (wide.empty()) {
            line.clear();
            return true;
        }
        const int needed = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
            wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
        if (needed <= 0) return false;
        line.resize(static_cast<size_t>(needed));
        return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
            wide.data(), static_cast<int>(wide.size()), line.data(), needed,
            nullptr, nullptr) == needed;
    }
#endif
    return static_cast<bool>(std::getline(std::cin, line));
}

std::vector<std::string> splitCommand(const std::string& line) {
    std::vector<std::string> args;
    std::string current;
    bool quoted = false;
    for (char c : line) {
        if (c == '"') quoted = !quoted;
        else if (std::isspace(static_cast<unsigned char>(c)) && !quoted) {
            if (!current.empty()) { args.push_back(current); current.clear(); }
        } else current.push_back(c);
    }
    if (!current.empty()) args.push_back(current);
    return args;
}

int executeCommand(const std::vector<std::string>& args) {
    if (args.empty()) return 0;
    const std::string& command = args[0];

    if (command == "help" || command == "--help" || command == "-h") { printHelp(); return 0; }
    if (command == "version" || command == "--version") {
        std::cout << "FACode Library Constructor " << VERSION << '\n'; return 0;
    }
    if (command == "clear" || command == "cls") {
#ifdef _WIN32
        std::system("cls");
#else
        std::system("clear");
#endif
        return 0;
    }
    if (command == "create" && args.size() == 2) return createLibrary(args[1]);
    if (command == "build" && args.size() == 2) return buildLibrary(args[1]);
    if (command == "test" && args.size() == 2) return testLibrary(args[1]);
    if (command == "info" && args.size() == 2) return libraryInfo(args[1]);
    if (command == "clean" && args.size() == 2) return cleanLibrary(args[1]);
    if (command == "add-function" && args.size() == 3) return addFunction(args[1], args[2]);

    if (command == "vs") {
        if (args.size() == 3 && args[1] == "set") return setVisualStudioPath(pathFromUtf8(args[2]));
        if (args.size() == 2 && args[1] == "test") return testVisualStudio();
        if (args.size() == 2 && args[1] == "info") return showVisualStudioInfo();
        printInfo("Usage: vs set <path> | vs test | vs info");
        return 1;
    }

    printError("Unknown command or wrong number of arguments. Type 'help'.");
    return 1;
}

int interactiveMode() {
    printHeader();
    std::cout << UI::green << "  Interactive console ready.\n" << UI::reset
              << "  Type " << UI::yellow << "help" << UI::reset
              << " for commands or " << UI::yellow << "exit" << UI::reset
              << " to close.\n\n";

    std::string line;
    while (true) {
        std::cout << UI::gray << "  [" << UI::reset
                  << UI::cyan << UI::bold << "FACodeLC" << UI::reset
                  << UI::gray << "]" << UI::purple << UI::bold << " > " << UI::reset;
        std::cout.flush();
        if (!readCommandLine(line)) break;
        const auto args = splitCommand(line);
        if (args.empty()) continue;
        if (args[0] == "exit" || args[0] == "quit") {
            std::cout << UI::cyan << "\n  Session closed. See you!\n" << UI::reset;
            return 0;
        }
        executeCommand(args);
        std::cout << '\n';
    }
    return 0;
}

} // namespace FACodeLC

// ============================================================
// ENTRY POINT
// ============================================================

int main(int argc, char* argv[]) {
    using namespace FACodeLC;
    UI::enable();

    if (argc == 1) return interactiveMode();

    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);

    printHeader();
    return executeCommand(args);
}
