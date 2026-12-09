#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <string>
#include <vector>
#include <algorithm>

static std::wstring environment(const wchar_t *name) {
    const DWORD size = GetEnvironmentVariableW(name, nullptr, 0);
    if (!size)
        return {};
    std::wstring result(size, L'\0');
    const DWORD written = GetEnvironmentVariableW(name, result.data(), size);
    result.resize(written);
    return result;
}
static bool file(const std::wstring &path) {
    const DWORD flags = GetFileAttributesW(path.c_str());
    return flags != INVALID_FILE_ATTRIBUTES && !(flags & FILE_ATTRIBUTE_DIRECTORY);
}
static std::wstring parent(const std::wstring &path) {
    const auto at = path.find_last_of(L"\\/");
    return at == std::wstring::npos ? L"" : path.substr(0, at);
}
static bool host(const std::wstring &directory) {
    const std::wstring core = directory + L"\\Qt6Core.dll";
    DWORD unused = 0, size = GetFileVersionInfoSizeW(core.c_str(), &unused);
    if (!size)
        return false;
    std::vector<BYTE> bytes(size);
    if (!GetFileVersionInfoW(core.c_str(), 0, size, bytes.data()))
        return false;
    VS_FIXEDFILEINFO *version = nullptr;
    UINT length = 0;
    if (!VerQueryValueW(bytes.data(), L"\\", reinterpret_cast<void **>(&version), &length) || !version)
        return false;
    return HIWORD(version->dwProductVersionMS) == 6 && LOWORD(version->dwProductVersionMS) == 12 &&
           file(directory + L"\\Qt6Gui.dll") && file(directory + L"\\Qt6Qml.dll") &&
           file(directory + L"\\Qt6Quick.dll") && file(directory + L"\\platforms\\qwindows.dll");
}
int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv)
        return 2;
    wchar_t name[32768]{};
    const DWORD count = GetModuleFileNameW(nullptr, name, 32768);
    if (!count || count >= 32768) {
        LocalFree(argv);
        return 2;
    }
    const std::wstring root = parent(name);
    bool background = GetFileType(GetStdHandle(STD_INPUT_HANDLE)) == FILE_TYPE_PIPE;
    for (int i = 1; i < argc; ++i)
        if (std::wstring(argv[i]) == L"--worker" || std::wstring(argv[i]) == L"--process")
            background = true;
    std::vector<std::wstring> candidates;
    const auto declared = environment(L"WS_QT_DIR");
    if (!declared.empty())
        candidates.push_back(declared);
    // Explorer starts outside the host. Resolve the same installed WinShun deployment.
    const auto local = environment(L"LOCALAPPDATA"), programs = environment(L"ProgramFiles");
    if (!local.empty())
        candidates.push_back(local + L"\\Programs\\WinShun");
    if (!programs.empty())
        candidates.push_back(programs + L"\\WinShun");
    std::wstring qt;
    for (const auto &candidate : candidates)
        if (host(candidate)) {
            qt = candidate;
            break;
        }
    if (qt.empty()) {
        const wchar_t *message = L"找不到兼容的 Win顺 Qt 6.12 运行环境，请安装或更新 Win顺后重试。";
        if (!background)
            MessageBoxW(nullptr, message, L"图片压缩", MB_OK | MB_ICONERROR);
        LocalFree(argv);
        return 3;
    }
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_USER_DIRS);
    AddDllDirectory(qt.c_str());
    AddDllDirectory(root.c_str());
    AddDllDirectory((root + L"\\lib").c_str());
    SetEnvironmentVariableW(L"WS_QT_DIR", qt.c_str());
    SetEnvironmentVariableW(L"WS_QT_QML_DIR", (qt + L"\\qml").c_str());
    SetEnvironmentVariableW(L"QT_PLUGIN_PATH", qt.c_str());
    SetEnvironmentVariableW(L"QML2_IMPORT_PATH", (qt + L"\\qml").c_str());
    SetEnvironmentVariableW(L"QML_IMPORT_PATH", (qt + L"\\qml").c_str());
    const std::wstring path = qt + L";" + root + L"\\lib;" + environment(L"PATH");
    SetEnvironmentVariableW(L"PATH", path.c_str());
    HMODULE app = LoadLibraryExW((root + L"\\ImageCompressApp.dll").c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_USER_DIRS);
    using Main = int(__cdecl *)(int, wchar_t **);
    const auto main = app ? reinterpret_cast<Main>(GetProcAddress(app, "imageCompressMain")) : nullptr;
    int status = 4;
    if (main)
        status = main(argc, argv);
    else if (!background) {
        const auto message =
            L"无法加载图片压缩组件，错误代码 " + std::to_wstring(GetLastError()) + L"。请重新安装插件。";
        MessageBoxW(nullptr, message.c_str(), L"图片压缩", MB_OK | MB_ICONERROR);
    }
    if (app)
        FreeLibrary(app);
    LocalFree(argv);
    return status;
}
