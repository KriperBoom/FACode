#pragma once

#ifndef FACODE_LIBS_CREATOR_H
#define FACODE_LIBS_CREATOR_H

#include <string>
#include <filesystem>

namespace FACodeLC {

    namespace fs = std::filesystem;

    // ========================================================
    // VERSION
    // ========================================================

    inline constexpr const char* VERSION = "0.1.0";

    // ========================================================
    // VISUAL STUDIO
    // ========================================================

    int setVisualStudioPath(const fs::path& path);
    int testVisualStudio();
    int showVisualStudioInfo();

    // ========================================================
    // PATHS
    // ========================================================

    fs::path visualStudioConfigPath();
    fs::path visualStudioPath();
    fs::path visualStudioDevCmd();

    fs::path executableDirectory();

    fs::path projectDirectory();

    fs::path librariesDirectory();

    fs::path libraryDirectory(const std::string& name);

    fs::path manifestPath(const std::string& name);

    fs::path cacheDirectory();

    // ========================================================
    // VALIDATION
    // ========================================================

    bool validName(const std::string& name);

    bool ensureLibrariesDirectory();

    // ========================================================
    // OUTPUT
    // ========================================================

    void printHeader();

    void printHelp();

    void printError(const std::string& message);

    void printSuccess(const std::string& message);

    void printInfo(const std::string& message);

    // ========================================================
    // LIBRARY MANAGEMENT
    // ========================================================

    int createLibrary(const std::string& name);

    int libraryInfo(const std::string& name);

    int testLibrary(const std::string& name);

    int cleanLibrary(const std::string& name);

    int buildLibrary(const std::string& name);

    int addFunction(
        const std::string& library,
        const std::string& function
    );

}

#endif // FACODE_LIBS_CREATOR_H
