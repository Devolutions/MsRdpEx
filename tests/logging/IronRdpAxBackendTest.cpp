#include <MsRdpEx/RdpCoreApi.h>

#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

// Verifies that MsRdpEx hands ironrdpax.dll activation through untouched (no class
// factory wrapper, no API hooks), while Microsoft ActiveX activation keeps both.

static void Check(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

static LRESULT CALLBACK OriginalInputProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    return DefWindowProcW(hWnd, message, wParam, lParam);
}

// MsRdpEx's RegisterClassW hook replaces the procedure of the RDP input window class.
static bool IsInputClassHooked()
{
    HINSTANCE application = GetModuleHandleW(NULL);
    WNDCLASSW inputClass = {};
    inputClass.hInstance = application;
    inputClass.lpfnWndProc = OriginalInputProc;
    inputClass.lpszClassName = L"IHWindowClass";
    Check(RegisterClassW(&inputClass) != 0, "Could not register the RDP input class");

    WNDCLASSW registered = {};
    Check(GetClassInfoW(application, L"IHWindowClass", &registered) != FALSE,
        "Could not find the registered RDP input class");
    Check(UnregisterClassW(L"IHWindowClass", application) != FALSE,
        "Could not unregister the RDP input class");

    return registered.lpfnWndProc != OriginalInputProc;
}

using GetClassObject = HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, LPVOID*);
using GetFactory = IClassFactory*(STDAPICALLTYPE*)();
using GetCount = LONG(STDAPICALLTYPE*)();

// MsRdpClient10NotSafeForScripting, one of the CLSIDs ironrdpax.dll accepts.
static const CLSID CLSID_RdpClient = { 0xA0C63C30, 0xF08D, 0x4AB4, { 0x90, 0x7C, 0x34, 0x90, 0x5D, 0x77, 0x0C, 0x7D } };

static IClassFactory* Activate(HMODULE msRdpEx)
{
    auto getClassObject = reinterpret_cast<GetClassObject>(GetProcAddress(msRdpEx, "DllGetClassObject"));
    Check(getClassObject != NULL, "MsRdpEx.dll does not export DllGetClassObject");

    IClassFactory* factory = NULL;
    Check(SUCCEEDED(getClassObject(CLSID_RdpClient, IID_IClassFactory, (LPVOID*)&factory)) && factory,
        "MsRdpEx.dll could not activate the RDP ActiveX class factory");
    return factory;
}

static IClassFactory* FixtureFactory(const wchar_t* fixturePath)
{
    HMODULE fixture = GetModuleHandleW(fixturePath);
    Check(fixture != NULL, "The selected ActiveX DLL was not loaded");
    auto getFactory = reinterpret_cast<GetFactory>(GetProcAddress(fixture, "FakeAx_GetClassFactory"));
    Check(getFactory != NULL, "Fixture export missing");
    return getFactory();
}

static void SetEnv(const wchar_t* name, const wchar_t* value)
{
    Check(SetEnvironmentVariableW(name, value) != FALSE, "Could not set an environment variable");
}

static void SetHooksEnabled(HMODULE msRdpEx, bool enabled)
{
    using Create = HRESULT(CDECL*)(REFIID, void**);
    auto create = reinterpret_cast<Create>(GetProcAddress(msRdpEx, "MsRdpEx_CreateInstance"));
    Check(create != NULL, "MsRdpEx_CreateInstance missing");

    IMsRdpExCoreApi* coreApi = NULL;
    Check(SUCCEEDED(create(__uuidof(IMsRdpExCoreApi), (void**)&coreApi)), "Core API failed");
    coreApi->SetAxHookEnabled(enabled);
    coreApi->Release();
}

static void ExpectLoaderRedirection(HMODULE msRdpEx, const wchar_t* mstscAxPath, bool redirected)
{
    HMODULE loaded = LoadLibraryW(mstscAxPath);
    Check(loaded != NULL, "Could not load the mstscax.dll test fixture");
    Check((loaded == msRdpEx) == redirected,
        redirected ? "IronRDP loader redirection was not enabled" : "IronRDP loader redirection was not disabled");
    FreeLibrary(loaded);
}

static void ExpectIronRdpActivation(HMODULE msRdpEx, const wchar_t* ironRdpAxPath)
{
    Check(!IsInputClassHooked(), "MsRdpEx attached API hooks for the IronRDP backend");

    IClassFactory* factory = Activate(msRdpEx);
    Check(factory == FixtureFactory(ironRdpAxPath),
        "MsRdpEx wrapped the ironrdpax.dll class factory instead of forwarding it");
    factory->Release();

    Check(!IsInputClassHooked(), "IronRDP activation attached API hooks");
}

static void ExpectMicrosoftActivation(HMODULE msRdpEx, const wchar_t* mstscAxPath, bool hooked)
{
    SetEnv(L"MSRDPEX_AXNAME", L"mstsc");
    SetEnv(L"MSRDPEX_MSTSCAX_DLL", mstscAxPath);

    IClassFactory* factory = Activate(msRdpEx);
    bool wrapped = (factory != FixtureFactory(mstscAxPath));
    factory->Release();

    Check(wrapped == hooked, "Microsoft ActiveX class factory wrapping does not match the hook state");
    Check(IsInputClassHooked() == hooked, "Microsoft ActiveX activation did not apply the expected hook state");
}

int wmain(int argc, wchar_t** argv)
{
    try
    {
        Check(argc == 5, "Expected MsRdpEx.dll, fake ironrdpax.dll, fake mstscax.dll and scenario");
        std::wstring msRdpExPath = std::filesystem::path(argv[1]).make_preferred().wstring();
        std::wstring ironRdpAxPath = std::filesystem::path(argv[2]).make_preferred().wstring();
        std::wstring mstscAxPath = std::filesystem::path(argv[3]).make_preferred().wstring();
        std::wstring scenario = argv[4];
        std::filesystem::path tempDir;

        SetEnv(L"MSRDPEX_LOG_ENABLED", L"0");
        SetEnv(L"MSRDPEX_HOOK_ENABLED", L"1");
        SetEnv(L"MSRDPEX_AX_BACKEND", NULL);
        SetEnv(L"MSRDPEX_AXNAME", NULL);
        SetEnv(L"MSRDPEX_MSTSCAX_DLL", NULL);
        SetEnv(L"MSRDPEX_IRONRDPAX_DLL", NULL);

        if (scenario == L"axname" || scenario == L"hooks-disabled")
        {
            SetEnv(L"MSRDPEX_AXNAME", L"ironrdp");
            SetEnv(L"MSRDPEX_IRONRDPAX_DLL", ironRdpAxPath.c_str());
        }
        else if (scenario == L"mstscax-dll")
        {
            SetEnv(L"MSRDPEX_MSTSCAX_DLL", ironRdpAxPath.c_str());
        }
        else if (scenario == L"default-path")
        {
            // NuGet layout: ironrdpax.dll is deployed beside MsRdpEx.dll.
            tempDir = std::filesystem::temp_directory_path() /
                (L"MsRdpEx-IronRdpAx-" + std::to_wstring(GetCurrentProcessId()));
            std::filesystem::create_directories(tempDir);
            std::filesystem::copy_file(msRdpExPath, tempDir / L"MsRdpEx.dll",
                std::filesystem::copy_options::overwrite_existing);
            std::filesystem::copy_file(ironRdpAxPath, tempDir / L"ironrdpax.dll",
                std::filesystem::copy_options::overwrite_existing);
            msRdpExPath = (tempDir / L"MsRdpEx.dll").wstring();
            ironRdpAxPath = (tempDir / L"ironrdpax.dll").wstring();
            SetEnv(L"MSRDPEX_AXNAME", L"ironrdpax");
        }
        else if (scenario == L"mstsc-client" || scenario == L"mstsc-client-toggle")
        {
            // mstscex: MsRdpEx detects the client process by its mstsc.exe file name.
            tempDir = std::filesystem::temp_directory_path() /
                (L"MsRdpEx-IronRdpAx-mstsc-" + std::to_wstring(GetCurrentProcessId()));
            std::filesystem::create_directories(tempDir);
            if (scenario == L"mstsc-client-toggle")
            {
                std::filesystem::copy_file(mstscAxPath, tempDir / L"mstscax.dll",
                    std::filesystem::copy_options::overwrite_existing);
                mstscAxPath = (tempDir / L"mstscax.dll").wstring();
            }
            wchar_t selfPath[MAX_PATH] = {};
            Check(GetModuleFileNameW(NULL, selfPath, MAX_PATH) != 0, "Could not get the test path");
            std::filesystem::path clientPath = tempDir / L"mstsc.exe";
            std::filesystem::copy_file(selfPath, clientPath, std::filesystem::copy_options::overwrite_existing);

            std::wstring commandLine = L"\"" + clientPath.wstring() + L"\" \"" + msRdpExPath + L"\" \"" +
                ironRdpAxPath + L"\" \"" + mstscAxPath + L"\" " +
                (scenario == L"mstsc-client-toggle" ? L"mstsc-client-toggle-run" : L"mstsc-client-run");
            STARTUPINFOW startupInfo = { sizeof(startupInfo) };
            PROCESS_INFORMATION processInfo = {};
            Check(CreateProcessW(clientPath.c_str(), commandLine.data(), NULL, NULL, FALSE, 0, NULL, NULL,
                &startupInfo, &processInfo) != FALSE, "Could not start mstsc.exe test process");
            WaitForSingleObject(processInfo.hProcess, INFINITE);
            DWORD exitCode = 1;
            GetExitCodeProcess(processInfo.hProcess, &exitCode);
            CloseHandle(processInfo.hThread);
            CloseHandle(processInfo.hProcess);

            std::error_code ignored;
            std::filesystem::remove_all(tempDir, ignored);
            Check(exitCode == 0, "mstsc.exe IronRDP client process failed");
            std::wcout << L"PASS: " << scenario << L'\n';
            return 0;
        }
        else if (scenario == L"mstsc-client-run")
        {
            SetEnv(L"MSRDPEX_MSTSCAX_DLL", ironRdpAxPath.c_str());
        }
        else if (scenario == L"mstsc-client-toggle-run")
        {
            SetEnv(L"MSRDPEX_HOOK_ENABLED", L"0");
            SetEnv(L"MSRDPEX_MSTSCAX_DLL", ironRdpAxPath.c_str());
        }
        else if (scenario != L"microsoft-default")
        {
            throw std::runtime_error("Unknown scenario");
        }

        HMODULE msRdpEx = LoadLibraryW(msRdpExPath.c_str());
        Check(msRdpEx != NULL, "Could not load MsRdpEx.dll");

        if (scenario == L"mstsc-client-run")
        {
            // mstsc.exe still loads "mstscax.dll" itself; MsRdpEx must stand in and forward to IronRDP.
            HMODULE mstscAx = LoadLibraryW(L"mstscax.dll");
            Check(mstscAx == msRdpEx, "mstsc.exe did not load MsRdpEx.dll in place of mstscax.dll");
            FreeLibrary(mstscAx);
        }

        if (scenario == L"microsoft-default")
        {
            Check(IsInputClassHooked(), "MsRdpEx no longer attaches API hooks by default");
            ExpectMicrosoftActivation(msRdpEx, mstscAxPath.c_str(), true);
        }
        else
        {
            ExpectIronRdpActivation(msRdpEx, ironRdpAxPath.c_str());

            if (scenario == L"axname")
            {
                // A later Microsoft ActiveX in the same process still gets its hooks.
                ExpectMicrosoftActivation(msRdpEx, mstscAxPath.c_str(), true);
            }
            else if (scenario == L"hooks-disabled")
            {
                SetHooksEnabled(msRdpEx, false);
                ExpectMicrosoftActivation(msRdpEx, mstscAxPath.c_str(), false);
            }
            else if (scenario == L"mstsc-client-toggle-run")
            {
                ExpectLoaderRedirection(msRdpEx, mstscAxPath.c_str(), false);
                SetHooksEnabled(msRdpEx, true);
                ExpectLoaderRedirection(msRdpEx, mstscAxPath.c_str(), true);
                SetHooksEnabled(msRdpEx, false);
                ExpectLoaderRedirection(msRdpEx, mstscAxPath.c_str(), false);
                SetHooksEnabled(msRdpEx, true);
                ExpectLoaderRedirection(msRdpEx, mstscAxPath.c_str(), true);
            }
        }

        Check(FreeLibrary(msRdpEx) != FALSE, "Could not unload MsRdpEx.dll");

        if (!tempDir.empty())
        {
            std::error_code ignored;
            std::filesystem::remove_all(tempDir, ignored);
        }

        std::wcout << L"PASS: " << scenario << L'\n';
        return 0;
    }
    catch (const std::exception& exception)
    {
        std::cerr << exception.what() << '\n';
        return 1;
    }
}
