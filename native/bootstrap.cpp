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
static bool qtRuntime(const std::wstring &directory) {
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
        if (std::wstring(argv[i]) == L"--worker" || std::wstring(argv[i]) == L"--process" ||
            std::wstring(argv[i]) == L"--runtime-info" || std::wstring(argv[i]) == L"--self-test" ||
            std::wstring(argv[i]) == L"--install-menu" || std::wstring(argv[i]) == L"--uninstall-menu")
            background = true;
    std::wstring qt;
#ifdef IMAGECOMPRESS_PORTABLE
    // The portable edition must not silently borrow an installed host runtime.
    const auto bundled = root + L"\\runtime";
    if (qtRuntime(bundled))
        qt = bundled;
#else
    std::vector<std::wstring> candidates;
    const auto declared = environment(L"WS_QT_DIR");
    if (!declared.empty())
        candidates.push_back(declared);
    const auto local = environment(L"LOCALAPPDATA"), programs = environment(L"ProgramFiles");
    if (!local.empty())
        candidates.push_back(local + L"\\Programs\\WinShun");
    if (!programs.empty())
        candidates.push_back(programs + L"\\WinShun");
    for (const auto &candidate : candidates)
        if (qtRuntime(candidate)) {
            qt = candidate;
            break;
        }
#endif
    if (qt.empty()) {
#ifdef IMAGECOMPRESS_PORTABLE
        const wchar_t *message = L"绿色版运行组件缺失或不兼容，请完整解压后运行 ImageCompress.exe。";
#else
        const wchar_t *message = L"找不到兼容的 Win顺 Qt 6.12 运行环境，请安装或更新 Win顺后重试。";
#endif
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
#ifdef IMAGECOMPRESS_PORTABLE
    SetEnvironmentVariableW(L"QT_QPA_PLATFORM_PLUGIN_PATH", (qt + L"\\platforms").c_str());
    SetEnvironmentVariableW(L"QML_DISK_CACHE_PATH", (root + L"\\data\\cache\\qml").c_str());
    SetEnvironmentVariableW(L"QT_DISABLE_SHADER_DISK_CACHE", L"1");
    SetEnvironmentVariableW(L"QSG_RHI_DISABLE_SHADER_DISK_CACHE", L"1");
    SetEnvironmentVariableW(L"QSG_RHI_PIPELINE_CACHE_SAVE", nullptr);
    SetEnvironmentVariableW(L"QSG_RHI_PIPELINE_CACHE_LOAD", nullptr);
#endif
    SetEnvironmentVariableW(L"QML2_IMPORT_PATH", (qt + L"\\qml").c_str());
    SetEnvironmentVariableW(L"QML_IMPORT_PATH", (qt + L"\\qml").c_str());
    const std::wstring path = qt + L";" + root + L"\\lib;" + environment(L"PATH");
    SetEnvironmentVariableW(L"PATH", path.c_str());
    HMODULE app = LoadLibraryExW((root + L"\\ImageCompressApp.dll").c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_USER_DIRS);
    using Main = int(__cdecl *)(int, wchar_t **);
    const auto main = app ? reinterpret_cast<Main>(GetProcAddress(app, "imageCompressMain")) : nullptr;
    int status = 4;
    if (main) {
#ifdef IMAGECOMPRESS_PORTABLE
        std::vector<wchar_t *> arguments{argv[0], const_cast<wchar_t *>(L"--portable")};
        if (argc == 1 || argv[1][0] != L'-') {
            arguments.push_back(const_cast<wchar_t *>(L"--ui"));
            if (argc > 1)
                arguments.push_back(const_cast<wchar_t *>(L"--"));
        }
        arguments.insert(arguments.end(), argv + 1, argv + argc);
        const int count = int(arguments.size());
        arguments.push_back(nullptr);
        status = main(count, arguments.data());
#else
        status = main(argc, argv);
#endif
    } else if (!background) {
#ifdef IMAGECOMPRESS_PORTABLE
        const auto recovery = L"。请重新完整解压绿色版。";
#else
        const auto recovery = L"。请重新安装插件。";
#endif
        const auto message = L"无法加载图片压缩组件，错误代码 " + std::to_wstring(GetLastError()) + recovery;
        MessageBoxW(nullptr, message.c_str(), L"图片压缩", MB_OK | MB_ICONERROR);
    }
    if (app)
        FreeLibrary(app);
    LocalFree(argv);
    return status;
}
