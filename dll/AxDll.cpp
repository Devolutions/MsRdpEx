
#include "MsRdpEx.h"

#include "MsRdpClient.h"

#include <MsRdpEx/MsRdpEx.h>

#include <MsRdpEx/Environment.h>

extern bool g_AxHookEnabled;

HRESULT CDECL MsRdpEx_AxDll_DllGetClassObject(fnDllGetClassObject pfnDllGetClassObject, REFCLSID rclsid, REFIID riid, LPVOID* ppv)
{
    HRESULT hr = pfnDllGetClassObject(rclsid, riid, ppv);

    if (!MsRdpEx_GetAxHookEnabled())
        return hr;

    if (riid == IID_IClassFactory)
    {
        if (hr == S_OK)
        {
            *ppv = MsRdpEx_CClassFactory_New(rclsid, (IClassFactory*) *ppv);
        }
    }

    return hr;
}

bool CDECL MsRdpEx_mstscax_Load(MsRdpEx_mstscax* dll, const char* filename)
{
    bool success = false;

    if (dll->initialized)
        return true;

    ZeroMemory(dll, sizeof(MsRdpEx_mstscax));

    dll->hModule = MsRdpEx_LoadLibrary(filename);

    MsRdpEx_LogPrint(DEBUG, "mstscax_load(%s): %p", filename, dll->hModule);

    if (!dll->hModule)
        goto exit;

    dll->DllCanUnloadNow = (fnDllCanUnloadNow)GetProcAddress(dll->hModule, "DllCanUnloadNow");
    dll->DllGetClassObject = (fnDllGetClassObject)GetProcAddress(dll->hModule, "DllGetClassObject");
    dll->DllRegisterServer = (fnDllRegisterServer)GetProcAddress(dll->hModule, "DllRegisterServer");
    dll->DllUnregisterServer = (fnDllUnregisterServer)GetProcAddress(dll->hModule, "DllUnregisterServer");
    dll->DllGetTscCtlVer = (fnDllGetTscCtlVer)GetProcAddress(dll->hModule, "DllGetTscCtlVer");
    dll->DllSetAuthProperties = (fnDllSetAuthProperties)GetProcAddress(dll->hModule, "DllSetAuthProperties");
    dll->DllGetClaimsToken = (fnDllGetClaimsToken9)GetProcAddress(dll->hModule, "DllGetClaimsToken");
    dll->DllSetClaimsToken = (fnDllSetClaimsToken)GetProcAddress(dll->hModule, "DllSetClaimsToken");
    dll->DllLogoffClaimsToken = (fnDllLogoffClaimsToken1)GetProcAddress(dll->hModule, "DllLogoffClaimsToken");
    dll->DllCancelAuthentication = (fnDllCancelAuthentication)GetProcAddress(dll->hModule, "DllCancelAuthentication");
    dll->DllDeleteSavedCreds = (fnDllDeleteSavedCreds)GetProcAddress(dll->hModule, "DllDeleteSavedCreds");

    if (dll->DllGetTscCtlVer)
    {
        dll->tscCtlVer = dll->DllGetTscCtlVer();
    }
    else if (MsRdpEx_UsePrivateAxLayout())
    {
        MsRdpEx_LogPrint(ERROR, "mstscax_load(%s): missing DllGetTscCtlVer", filename);
        goto exit;
    }
    else
    {
        MsRdpEx_LogPrint(DEBUG, "mstscax_load(%s): DllGetTscCtlVer is unavailable in public mode", filename);
    }

    success = true;
exit:
    dll->initialized = true;
    return success;
}

bool CDECL MsRdpEx_mstscax_Init(MsRdpEx_mstscax* dll)
{
    bool success = false;
    char* axPath = NULL;

    if (dll->initialized)
        return true;

    axPath = MsRdpEx_GetEnv("MSRDPEX_MSTSCAX_DLL");

    if (!axPath)
        axPath = _strdup(MsRdpEx_GetPath(MSRDPEX_MSTSCAX_DLL_PATH));

    if (!axPath)
        goto exit;

    success = MsRdpEx_mstscax_Load(dll, axPath);
exit:
    free(axPath);
    return success;
}

void CDECL MsRdpEx_mstscax_Uninit(MsRdpEx_mstscax* dll)
{
    if (dll->hModule) {
        FreeLibrary(dll->hModule);
        dll->hModule = NULL;
    }

    ZeroMemory(dll, sizeof(MsRdpEx_mstscax));
}

bool CDECL MsRdpEx_rdclientax_Load(MsRdpEx_rdclientax* dll, const char* filename)
{
    bool success = false;

    if (dll->initialized)
        return true;

    ZeroMemory(dll, sizeof(MsRdpEx_rdclientax));

    dll->hModule = MsRdpEx_LoadLibrary(filename);

    MsRdpEx_LogPrint(DEBUG, "rdclientax_load(%s): %p", filename, dll->hModule);

    if (!dll->hModule)
        goto exit;

    dll->DllCanUnloadNow = (fnDllCanUnloadNow)GetProcAddress(dll->hModule, "DllCanUnloadNow");
    dll->DllGetClassObject = (fnDllGetClassObject)GetProcAddress(dll->hModule, "DllGetClassObject");
    dll->DllRegisterServer = (fnDllRegisterServer)GetProcAddress(dll->hModule, "DllRegisterServer");
    dll->DllUnregisterServer = (fnDllUnregisterServer)GetProcAddress(dll->hModule, "DllUnregisterServer");
    dll->DllGetTscCtlVer = (fnDllGetTscCtlVer)GetProcAddress(dll->hModule, "DllGetTscCtlVer");
    dll->DllGetNewActivityId = (fnDllGetNewActivityId)GetProcAddress(dll->hModule, "DllGetNewActivityId");
    dll->DllSetAuthProperties = (fnDllSetAuthProperties)GetProcAddress(dll->hModule, "DllSetAuthProperties");
    dll->DllGetClaimsToken = (fnDllGetClaimsToken19)GetProcAddress(dll->hModule, "DllGetClaimsToken");
    dll->DllSetClaimsToken = (fnDllSetClaimsToken)GetProcAddress(dll->hModule, "DllSetClaimsToken");
    dll->DllLogoffClaimsToken = (fnDllLogoffClaimsToken3)GetProcAddress(dll->hModule, "DllLogoffClaimsToken");
    dll->DllCancelAuthentication = (fnDllCancelAuthentication)GetProcAddress(dll->hModule, "DllCancelAuthentication");
    dll->DllDeleteSavedCreds = (fnDllDeleteSavedCreds)GetProcAddress(dll->hModule, "DllDeleteSavedCreds");
    dll->DllPreCleanUp = (fnDllPreCleanUp)GetProcAddress(dll->hModule, "DllPreCleanUp");

    dll->tscCtlVer = dll->DllGetTscCtlVer();

    success = true;
exit:
    dll->initialized = true;
    return success;
}

bool CDECL MsRdpEx_rdclientax_Init(MsRdpEx_rdclientax* dll)
{
    bool success = false;
    char* axPath = NULL;

    if (dll->initialized)
        return true;

    axPath = MsRdpEx_GetEnv("MSRDPEX_RDCLIENTAX_DLL");

    if (!axPath)
        axPath = _strdup(MsRdpEx_GetPath(MSRDPEX_RDCLIENTAX_DLL_PATH));

    if (!axPath)
        goto exit;

    success = MsRdpEx_rdclientax_Load(dll, axPath);
exit:
    free(axPath);
    return success;
}

void CDECL MsRdpEx_rdclientax_Uninit(MsRdpEx_rdclientax* dll)
{
    if (dll->hModule) {
        FreeLibrary(dll->hModule);
        dll->hModule = NULL;
    }

    ZeroMemory(dll, sizeof(MsRdpEx_rdclientax));
}

static bool MsRdpEx_IsIronRdpAxFileName(const char* path)
{
    return MsRdpEx_StringIEquals(MsRdpEx_FileBase(path), "ironrdpax.dll");
}

// Returns the ironrdpax.dll path to load when the IronRDP backend is selected, otherwise NULL.
// The IronRDP backend is selected by the "ironrdp"/"ironrdpax" ActiveX name, an ActiveX name that is a
// path to ironrdpax.dll, or (for mstsc-style names) an MSRDPEX_MSTSCAX_DLL override naming ironrdpax.dll.
char* CDECL MsRdpEx_GetIronRdpAxPath(const char* axName)
{
    if (MsRdpEx_StringIEquals(axName, "ironrdp") || MsRdpEx_StringIEquals(axName, "ironrdpax"))
    {
        char* axPath = MsRdpEx_GetEnv("MSRDPEX_IRONRDPAX_DLL");

        if (axPath)
            return axPath;

        const char* libraryDir = MsRdpEx_GetPath(MSRDPEX_LIBRARY_DIR_PATH);
        size_t size = strlen(libraryDir ? libraryDir : "") + sizeof("ironrdpax.dll");
        axPath = (char*)malloc(size);

        if (axPath)
            sprintf_s(axPath, size, "%s%s", libraryDir ? libraryDir : "", "ironrdpax.dll");

        return axPath;
    }

    if (MsRdpEx_IsIronRdpAxFileName(axName))
        return _strdup(axName);

    if (MsRdpEx_StringIEquals(axName, "msrdc") || MsRdpEx_StringIEquals(axName, "rdclientax"))
        return NULL;

    char* mstscaxPath = MsRdpEx_GetEnv("MSRDPEX_MSTSCAX_DLL");

    if (MsRdpEx_IsIronRdpAxFileName(mstscaxPath))
        return mstscaxPath;

    free(mstscaxPath);
    return NULL;
}

static SRWLOCK g_IronRdpAxLock = SRWLOCK_INIT;

#ifdef MSRDPEX_TESTING
extern "C" __declspec(dllexport) void CDECL MsRdpEx_TestAcquireIronRdpAxLock()
{
    AcquireSRWLockExclusive(&g_IronRdpAxLock);
}
#endif

bool CDECL MsRdpEx_ironrdpax_Load(MsRdpEx_ironrdpax* dll, const char* filename)
{
    bool success = false;

    AcquireSRWLockExclusive(&g_IronRdpAxLock);

    if (dll->initialized)
    {
        if (!MsRdpEx_StringIEquals(dll->filename, filename))
        {
            MsRdpEx_LogPrint(WARN, "ironrdpax_load(%s): already loaded from %s", filename, dll->filename);
        }

        success = true;
        goto exit;
    }

    ZeroMemory(dll, sizeof(MsRdpEx_ironrdpax));

    dll->hModule = MsRdpEx_LoadLibrary(filename);

    MsRdpEx_LogPrint(DEBUG, "ironrdpax_load(%s): %p", filename, dll->hModule);

    if (!dll->hModule)
        goto exit;

    dll->DllCanUnloadNow = (fnDllCanUnloadNow)GetProcAddress(dll->hModule, "DllCanUnloadNow");
    dll->DllGetClassObject = (fnDllGetClassObject)GetProcAddress(dll->hModule, "DllGetClassObject");

    if (!dll->DllGetClassObject)
    {
        MsRdpEx_LogPrint(ERROR, "ironrdpax_load(%s): missing DllGetClassObject", filename);
        FreeLibrary(dll->hModule);
        ZeroMemory(dll, sizeof(MsRdpEx_ironrdpax));
        goto exit;
    }

    dll->filename = _strdup(filename);
    dll->initialized = true;
    success = true;
exit:
    ReleaseSRWLockExclusive(&g_IronRdpAxLock);
    return success;
}

void CDECL MsRdpEx_ironrdpax_Uninit(MsRdpEx_ironrdpax* dll)
{
    AcquireSRWLockExclusive(&g_IronRdpAxLock);

    if (dll->hModule) {
        FreeLibrary(dll->hModule);
        dll->hModule = NULL;
    }

    free(dll->filename);
    ZeroMemory(dll, sizeof(MsRdpEx_ironrdpax));

    ReleaseSRWLockExclusive(&g_IronRdpAxLock);
}
