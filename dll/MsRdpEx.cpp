
#include "MsRdpEx.h"
#include "GatewayIsolation.h"

#include <MsRdpEx/MsRdpEx.h>
#include <MsRdpEx/Environment.h>
#include <MsRdpEx/Stopwatch.h>
#include <MsRdpEx/RdpInstance.h>
#include <MsRdpEx/Detours.h>

#include "RdpDvcClient.h"
#include "RdpInstanceInternal.h"

#include <stdarg.h>
#include <comutil.h>

static HMODULE g_hModule = NULL;

static bool g_AxHookEnabled = true;
static bool g_AxHooksDeferred = false;
static bool g_IsOOBClient = false;
static bool g_IsClientProcess = false;
static bool g_IsIronRdpClient = false;
static SRWLOCK g_AxHooksLock = SRWLOCK_INIT;

MsRdpEx_mstscax g_mstscax = { 0 };
MsRdpEx_rdclientax g_rdclientax = { 0 };
MsRdpEx_ironrdpax g_ironrdpax = { 0 };

static void MsRdpEx_EnsureAxHooksForMicrosoftAx();

// ironrdpax.dll implements the MsRdpEx extensions natively, so its class factory is returned as-is:
// no CMsRdpClient wrapper, no extended-settings interception and no API hooks.
static HRESULT MsRdpEx_IronRdpAx_DllGetClassObject(const char* axPath, REFCLSID rclsid, REFIID riid, LPVOID* ppv,
    const char* clsid, const char* iid)
{
    if (!MsRdpEx_ironrdpax_Load(&g_ironrdpax, axPath)) {
        MsRdpEx_LogPrint(ERROR, "DllGetClassObject_ironrdpax(%s, %s): cannot load %s", clsid, iid, axPath);

        if (ppv)
            *ppv = NULL;

        return HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
    }

    MsRdpEx_LogPrint(DEBUG, "DllGetClassObject_ironrdpax(%s, %s)", clsid, iid);
    return g_ironrdpax.DllGetClassObject(rclsid, riid, ppv);
}

HRESULT STDAPICALLTYPE DllCanUnloadNow()
{
    MsRdpEx_LogPrint(DEBUG, "DllCanUnloadNow");
    return S_FALSE;
}

HRESULT STDAPICALLTYPE DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID* ppv)
{
    HRESULT hr = E_UNEXPECTED;
    char clsid[MSRDPEX_GUID_STRING_SIZE];
    char iid[MSRDPEX_GUID_STRING_SIZE];
    const GUID* pclsid = reinterpret_cast<const GUID*>(&rclsid);
    const GUID* piid = reinterpret_cast<const GUID*>(&riid);

    MsRdpEx_GuidBinToStr(pclsid, clsid, 0);
    MsRdpEx_GuidBinToStr(piid, iid, 0);

    IMsRdpExInstance* instance = MsRdpEx_InstanceManager_AcquireBySessionId(pclsid);

    if (instance) {
        hr = DllGetClassObject_DvcPlugin(rclsid, riid, ppv);
        MsRdpEx_LogPrint(DEBUG, "DllGetClassObject_DvcPlugin(%s, %s) with instance %p, hr = 0x%08X", clsid, iid, instance, hr);
        instance->Release();
        return hr;
    }

    if (g_IsClientProcess) {
        if (g_IsOOBClient) {
            MsRdpEx_LogPrint(DEBUG, "DllGetClassObject_rdclientax(%s, %s)", clsid, iid);
            hr = MsRdpEx_AxDll_DllGetClassObject(g_rdclientax.DllGetClassObject, rclsid, riid, ppv);
        }
        else if (g_IsIronRdpClient) {
            MsRdpEx_LogPrint(DEBUG, "DllGetClassObject_ironrdpax(%s, %s)", clsid, iid);
            hr = g_mstscax.DllGetClassObject ? g_mstscax.DllGetClassObject(rclsid, riid, ppv) : E_UNEXPECTED;
        }
        else {
            MsRdpEx_LogPrint(DEBUG, "DllGetClassObject_mstscax(%s, %s)", clsid, iid);
            hr = MsRdpEx_AxDll_DllGetClassObject(g_mstscax.DllGetClassObject, rclsid, riid, ppv);
        }
    }
    else {
        char* axName = MsRdpEx_GetEnv("MSRDPEX_AXNAME");
        char* ironRdpAxPath = MsRdpEx_GetIronRdpAxPath(axName);

        MsRdpEx_LogPrint(DEBUG, "DllGetClassObject axName: %s", axName ? axName : "");

        if (ironRdpAxPath) {
            hr = MsRdpEx_IronRdpAx_DllGetClassObject(ironRdpAxPath, rclsid, riid, ppv, clsid, iid);
        }
        else if (MsRdpEx_StringIEquals(axName, "msrdc") || MsRdpEx_StringIEquals(axName, "rdclientax")) {
            MsRdpEx_EnsureAxHooksForMicrosoftAx();

            if (MsRdpEx_rdclientax_Init(&g_rdclientax)) {
                MsRdpEx_LogPrint(DEBUG, "DllGetClassObject_rdclientax(%s, %s)", clsid, iid);
                hr = MsRdpEx_AxDll_DllGetClassObject(g_rdclientax.DllGetClassObject, rclsid, riid, ppv);
            }
            else {
                MsRdpEx_LogPrint(ERROR, "DllGetClassObject_rdclientax(%s, %s): init failure!", clsid, iid);
            }
        }
        else { // mstsc, mstscax
            MsRdpEx_EnsureAxHooksForMicrosoftAx();

            if (MsRdpEx_mstscax_Init(&g_mstscax)) {
                MsRdpEx_LogPrint(DEBUG, "DllGetClassObject_mstscax(%s, %s)", clsid, iid);
                hr = MsRdpEx_AxDll_DllGetClassObject(g_mstscax.DllGetClassObject, rclsid, riid, ppv);
            }
            else {
                MsRdpEx_LogPrint(ERROR, "DllGetClassObject_mstscax(%s, %s): init failure!", clsid, iid);
            }
        }

        free(ironRdpAxPath);
        free(axName);
    }

    return hr;
}

HRESULT STDAPICALLTYPE MsRdpEx_DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID* ppv)
{
    return DllGetClassObject(rclsid, riid, ppv);
}

HRESULT STDAPICALLTYPE DllRegisterServer()
{
    MsRdpEx_LogPrint(DEBUG, "DllRegisterServer");
    return S_OK;
}

HRESULT STDAPICALLTYPE DllUnregisterServer()
{
    MsRdpEx_LogPrint(DEBUG, "DllUnregisterServer");
    return S_OK;
}

uint64_t DllGetTscCtlVer()
{
    uint64_t version = 0;

    if (g_IsOOBClient) {
        if (g_rdclientax.DllGetTscCtlVer)
            version = g_rdclientax.DllGetTscCtlVer();
    }
    else {
        if (g_mstscax.DllGetTscCtlVer)
            version = g_mstscax.DllGetTscCtlVer();
    }

    MsRdpEx_LogPrint(DEBUG, "DllGetTscCtlVer: 0x%04X", (unsigned int)version);

    return version;
}

HRESULT DllGetNewActivityId(BSTR* pbstrActivityId)
{
    HRESULT hr = E_UNEXPECTED;

    MsRdpEx_LogPrint(DEBUG, "DllGetNewActivityId");

    if (g_IsOOBClient) {
        if (g_rdclientax.DllGetNewActivityId) {
            hr = g_rdclientax.DllGetNewActivityId(pbstrActivityId);
        }
    }
    else {
        // unsupported
    }

    return hr;
}

HRESULT DllSetAuthProperties(uint64_t properties)
{
    HRESULT hr = E_UNEXPECTED;

    MsRdpEx_LogPrint(DEBUG, "DllSetAuthProperties");

    if (g_IsOOBClient) {
        hr = g_rdclientax.DllSetAuthProperties(properties);
    }
    else {
        hr = g_mstscax.DllSetAuthProperties(properties);
    }

    return hr;
}

HRESULT DllSetClaimsToken(uint64_t a1, uint64_t a2, BSTR refreshToken)
{
    HRESULT hr = E_UNEXPECTED;
    MsRdpEx_LogPrint(DEBUG, "DllSetClaimsToken");

    if (g_IsOOBClient) {
        hr = g_rdclientax.DllSetClaimsToken(a1, a2, refreshToken);
    }
    else {
        hr = g_mstscax.DllSetClaimsToken(a1, a2, refreshToken);
    }

    return hr;
}

HRESULT DllGetClaimsToken(
    BSTR clientAddress,
    BSTR claimsHint,
    BSTR userNameHint,
    BSTR userDomainHint,
    UINT uiSilentRetrievalMode,
    BOOL allowCredPrompt,
    HWND parentWindow,
    ...)
{
    void* cloudPCParameters;
    BSTR* claimsToken;
    BSTR* actualAuthority;
    BSTR* actualUserName;
    RECT* position;
    BSTR windowTitle;
    BSTR logonCertAuthority;
    BSTR* resultMsg;
    BSTR avdActivityId;
    BOOL* isAcquiredSilently;
    BOOL* isRetriableError;
    HRESULT hr = E_UNEXPECTED;

    MsRdpEx_LogPrint(DEBUG, "DllGetClaimsToken");

    if (g_IsOOBClient) {
        va_list vl;
        va_start(vl, parentWindow);
        DWORD version = g_rdclientax.tscCtlVer;

        if (version >= 4065) {
            void* cloudPCParameters = va_arg(vl, void*);
            BSTR* claimsToken = va_arg(vl, BSTR*);
            BSTR* actualAuthority = va_arg(vl, BSTR*);
            BSTR* actualUserName = va_arg(vl, BSTR*);
            RECT* position = va_arg(vl, RECT*);
            BSTR windowTitle = va_arg(vl, BSTR);
            BSTR logonCertAuthority = va_arg(vl, BSTR);
            BSTR* resultMsg = va_arg(vl, BSTR*);
            BSTR avdActivityId = va_arg(vl, BSTR);
            BOOL* isAcquiredSilently = va_arg(vl, BOOL*);
            BOOL* isRetriableError = va_arg(vl, BOOL*);
            BSTR diagnosticsUrl = va_arg(vl, BSTR);
            BOOL invalidateCache = va_arg(vl, BOOL);
            BSTR resourceAppId = va_arg(vl, BSTR);

            char* clientAddressA = NULL;
            char* claimsHintA = NULL;
            char* userNameHintA = NULL;
            char* userDomainHintA = NULL;
            char* windowTitleA = NULL;
            char* logonCertAuthorityA = NULL;
            char* avdActivityIdA = NULL;
            char* diagnosticsUrlA = NULL;
            char* claimsTokenA = NULL;
            char* actualAuthorityA = NULL;
            char* actualUserNameA = NULL;
            char* resultMsgA = NULL;

            if (clientAddress)
                clientAddressA = _com_util::ConvertBSTRToString(clientAddress);

            if (claimsHint)
                claimsHintA = _com_util::ConvertBSTRToString(claimsHint);

            if (userNameHint)
                userNameHintA = _com_util::ConvertBSTRToString(userNameHint);

            if (userDomainHint)
                userDomainHintA = _com_util::ConvertBSTRToString(userDomainHint);

            if (windowTitle)
                windowTitleA = _com_util::ConvertBSTRToString(windowTitle);

            if (logonCertAuthority)
                logonCertAuthorityA = _com_util::ConvertBSTRToString(logonCertAuthority);

            if (avdActivityId)
                avdActivityIdA = _com_util::ConvertBSTRToString(avdActivityId);

            if (diagnosticsUrl)
                diagnosticsUrlA = _com_util::ConvertBSTRToString(diagnosticsUrl);

            MsRdpEx_LogPrint(DEBUG, "DllGetClaimsToken20");
            MsRdpEx_LogPrint(DEBUG, "    clientAddress: %s", clientAddressA);
            MsRdpEx_LogPrint(DEBUG, "    claimsHint: %s", claimsHintA);
            MsRdpEx_LogPrint(DEBUG, "    userNameHint: %s", userNameHintA);
            MsRdpEx_LogPrint(DEBUG, "    userDomainHint: %s", userDomainHintA);
            MsRdpEx_LogPrint(DEBUG, "    uiSilentRetrievalMode: %d", uiSilentRetrievalMode);
            MsRdpEx_LogPrint(DEBUG, "    allowCredPrompt: %d", allowCredPrompt);
            MsRdpEx_LogPrint(DEBUG, "    windowTitle: %s", windowTitleA);
            MsRdpEx_LogPrint(DEBUG, "    logonCertAuthority: %s", logonCertAuthorityA);
            MsRdpEx_LogPrint(DEBUG, "    avdActivityId: %s", avdActivityIdA);
            MsRdpEx_LogPrint(DEBUG, "    diagnosticsUrl: %s", diagnosticsUrlA);

            hr = ((fnDllGetClaimsToken21)g_rdclientax.DllGetClaimsToken)(
                clientAddress,
                claimsHint,
                userNameHint,
                userDomainHint,
                uiSilentRetrievalMode,
                allowCredPrompt,
                parentWindow,
                cloudPCParameters,
                claimsToken,
                actualAuthority,
                actualUserName,
                position,
                windowTitle,
                logonCertAuthority,
                resultMsg,
                avdActivityId,
                isAcquiredSilently,
                isRetriableError,
                diagnosticsUrl,
                invalidateCache,
                resourceAppId);

            if (claimsToken && *claimsToken)
                claimsTokenA = _com_util::ConvertBSTRToString(*claimsToken);

            if (actualAuthority && *actualAuthority)
                actualAuthorityA = _com_util::ConvertBSTRToString(*actualAuthority);

            if (actualUserName && *actualUserName)
                actualUserNameA = _com_util::ConvertBSTRToString(*actualUserName);

            if (resultMsg && *resultMsg)
                resultMsgA = _com_util::ConvertBSTRToString(*resultMsg);

            BOOL bisAcquiredSilently = isAcquiredSilently ? *isAcquiredSilently : FALSE;
            BOOL bIsRetriableError = isRetriableError ? *isRetriableError : FALSE;

            //MsRdpEx_LogPrint(DEBUG, "    claimsToken: %s", claimsTokenA);
            MsRdpEx_LogPrint(DEBUG, "    actualAuthority: %s", actualAuthorityA);
            MsRdpEx_LogPrint(DEBUG, "    actualUserName: %s", actualUserNameA);
            MsRdpEx_LogPrint(DEBUG, "    resultMsg: %s", resultMsgA);
            MsRdpEx_LogPrint(DEBUG, "    isAcquiredSilently: %d", bisAcquiredSilently);
            MsRdpEx_LogPrint(DEBUG, "    isRetriableError: %d", bIsRetriableError);
            MsRdpEx_LogPrint(DEBUG, "    hresult: 0x%08X", hr);

            free(clientAddressA);
            free(claimsHintA);
            free(userNameHintA);
            free(userDomainHintA);
            free(windowTitleA);
            free(logonCertAuthorityA);
            free(avdActivityIdA);
            free(diagnosticsUrlA);
            free(claimsTokenA);
            free(actualAuthorityA);
            free(actualUserNameA);
            free(resultMsgA);
        }
        else if (version >= 3004) {
            BSTR* claimsToken = va_arg(vl, BSTR*);
            BSTR* actualAuthority = va_arg(vl, BSTR*);
            BSTR* actualUserName = va_arg(vl, BSTR*);
            RECT* position = va_arg(vl, RECT*);
            BSTR windowTitle = va_arg(vl, BSTR);
            BSTR logonCertAuthority = va_arg(vl, BSTR);
            BSTR* resultMsg = va_arg(vl, BSTR*);
            BSTR avdActivityId = va_arg(vl, BSTR);
            BOOL* isAcquiredSilently = va_arg(vl, BOOL*);
            BOOL* isRetriableError = va_arg(vl, BOOL*);
            BOOL invalidateCache = va_arg(vl, BOOL);
            BSTR resourceAppId = va_arg(vl, BSTR);

            char* clientAddressA = NULL;
            char* claimsHintA = NULL;
            char* userNameHintA = NULL;
            char* userDomainHintA = NULL;
            char* windowTitleA = NULL;
            char* logonCertAuthorityA = NULL;
            char* avdActivityIdA = NULL;
            char* claimsTokenA = NULL;
            char* actualAuthorityA = NULL;
            char* actualUserNameA = NULL;
            char* resultMsgA = NULL;

            if (clientAddress)
                clientAddressA = _com_util::ConvertBSTRToString(clientAddress);

            if (claimsHint)
                claimsHintA = _com_util::ConvertBSTRToString(claimsHint);

            if (userNameHint)
                userNameHintA = _com_util::ConvertBSTRToString(userNameHint);

            if (userDomainHint)
                userDomainHintA = _com_util::ConvertBSTRToString(userDomainHint);

            if (windowTitle)
                windowTitleA = _com_util::ConvertBSTRToString(windowTitle);

            if (logonCertAuthority)
                logonCertAuthorityA = _com_util::ConvertBSTRToString(logonCertAuthority);

            if (avdActivityId)
                avdActivityIdA = _com_util::ConvertBSTRToString(avdActivityId);

            MsRdpEx_LogPrint(DEBUG, "DllGetClaimsToken19");
            MsRdpEx_LogPrint(DEBUG, "    clientAddress: %s", clientAddressA);
            MsRdpEx_LogPrint(DEBUG, "    claimsHint: %s", claimsHintA);
            MsRdpEx_LogPrint(DEBUG, "    userNameHint: %s", userNameHintA);
            MsRdpEx_LogPrint(DEBUG, "    userDomainHint: %s", userDomainHintA);
            MsRdpEx_LogPrint(DEBUG, "    uiSilentRetrievalMode: %d", uiSilentRetrievalMode);
            MsRdpEx_LogPrint(DEBUG, "    allowCredPrompt: %d", allowCredPrompt);
            MsRdpEx_LogPrint(DEBUG, "    windowTitle: %s", windowTitleA);
            MsRdpEx_LogPrint(DEBUG, "    logonCertAuthority: %s", logonCertAuthorityA);
            MsRdpEx_LogPrint(DEBUG, "    avdActivityId: %s", avdActivityIdA);

            hr = ((fnDllGetClaimsToken19)g_rdclientax.DllGetClaimsToken)(
                clientAddress,
                claimsHint,
                userNameHint,
                userDomainHint,
                uiSilentRetrievalMode,
                allowCredPrompt,
                parentWindow,
                claimsToken,
                actualAuthority,
                actualUserName,
                position,
                windowTitle,
                logonCertAuthority,
                resultMsg,
                avdActivityId,
                isAcquiredSilently,
                isRetriableError,
                invalidateCache,
                resourceAppId);
            
            if (claimsToken && *claimsToken)
                claimsTokenA = _com_util::ConvertBSTRToString(*claimsToken);

            if (actualAuthority && *actualAuthority)
                actualAuthorityA = _com_util::ConvertBSTRToString(*actualAuthority);

            if (actualUserName && *actualUserName)
                actualUserNameA = _com_util::ConvertBSTRToString(*actualUserName);

            if (resultMsg && *resultMsg)
                resultMsgA = _com_util::ConvertBSTRToString(*resultMsg);

            BOOL bisAcquiredSilently = isAcquiredSilently ? *isAcquiredSilently : FALSE;
            BOOL bIsRetriableError = isRetriableError ? *isRetriableError : FALSE;
            
            //MsRdpEx_LogPrint(DEBUG, "    claimsToken: %s", claimsTokenA);
            MsRdpEx_LogPrint(DEBUG, "    actualAuthority: %s", actualAuthorityA);
            MsRdpEx_LogPrint(DEBUG, "    actualUserName: %s", actualUserNameA);
            MsRdpEx_LogPrint(DEBUG, "    resultMsg: %s", resultMsgA);
            MsRdpEx_LogPrint(DEBUG, "    isAcquiredSilently: %d", bisAcquiredSilently);
            MsRdpEx_LogPrint(DEBUG, "    isRetriableError: %d", bIsRetriableError);
            MsRdpEx_LogPrint(DEBUG, "    hresult: 0x%08X", hr);

            free(clientAddressA);
            free(claimsHintA);
            free(userNameHintA);
            free(userDomainHintA);
            free(windowTitleA);
            free(logonCertAuthorityA);
            free(avdActivityIdA);
            free(claimsTokenA);
            free(actualAuthorityA);
            free(actualUserNameA);
            free(resultMsgA);
        }
        else if (version >= 2606) {
            BSTR* claimsToken = va_arg(vl, BSTR*);
            BSTR* actualAuthority = va_arg(vl, BSTR*);
            BSTR* actualUserName = va_arg(vl, BSTR*);
            RECT* position = va_arg(vl, RECT*);
            BSTR windowTitle = va_arg(vl, BSTR);
            BSTR logonCertAuthority = va_arg(vl, BSTR);
            BSTR* resultMsg = va_arg(vl, BSTR*);
            BSTR avdActivityId = va_arg(vl, BSTR);
            BOOL* isAcquiredSilently = va_arg(vl, BOOL*);
            BOOL* isRetriableError = va_arg(vl, BOOL*);
            BSTR resourceAppId = va_arg(vl, BSTR);

            hr = ((fnDllGetClaimsToken18)g_rdclientax.DllGetClaimsToken)(
                clientAddress,
                claimsHint,
                userNameHint,
                userDomainHint,
                uiSilentRetrievalMode,
                allowCredPrompt,
                parentWindow,
                claimsToken,
                actualAuthority,
                actualUserName,
                position,
                windowTitle,
                logonCertAuthority,
                resultMsg,
                avdActivityId,
                isAcquiredSilently,
                isRetriableError,
                resourceAppId);
        }
        else {
            BSTR* claimsToken = va_arg(vl, BSTR*);
            BSTR* actualAuthority = va_arg(vl, BSTR*);
            BSTR* actualUserName = va_arg(vl, BSTR*);
            RECT* position = va_arg(vl, RECT*);
            BSTR windowTitle = va_arg(vl, BSTR);
            BSTR logonCertAuthority = va_arg(vl, BSTR);
            BSTR* resultMsg = va_arg(vl, BSTR*);
            BSTR avdActivityId = va_arg(vl, BSTR);
            BOOL* isAcquiredSilently = va_arg(vl, BOOL*);
            BOOL* isRetriableError = va_arg(vl, BOOL*);

            hr = ((fnDllGetClaimsToken17)g_rdclientax.DllGetClaimsToken)(
                clientAddress,
                claimsHint,
                userNameHint,
                userDomainHint,
                uiSilentRetrievalMode,
                allowCredPrompt,
                parentWindow,
                claimsToken,
                actualAuthority,
                actualUserName,
                position,
                windowTitle,
                logonCertAuthority,
                resultMsg,
                avdActivityId,
                isAcquiredSilently,
                isRetriableError);
        }

        va_end(vl);
    }
    else {
        // this function is never called in mstscax.dll
    }

    return hr;
}

HRESULT MsRdpEx_GetClaimsToken(
    BSTR clientAddress,
    BSTR claimsHint,
    BSTR userNameHint,
    BSTR userDomainHint,
    UINT uiSilentRetrievalMode,
    BOOL allowCredPrompt,
    HWND parentWindow,
    BSTR* claimsToken,
    BSTR* actualAuthority,
    BSTR* actualUserName,
    RECT* position,
    BSTR windowTitle,
    BSTR logonCertAuthority,
    BSTR* resultMsg,
    BSTR avdActivityId,
    BOOL* isAcquiredSilently,
    BOOL* isRetriableError,
    BOOL invalidateCache,
    BSTR resourceAppId)
{
    HRESULT hr = E_UNEXPECTED;

    MsRdpEx_LogPrint(DEBUG, "MsRdpEx_GetClaimsToken");

    if (true) {
        DWORD version = g_rdclientax.tscCtlVer;

        if (version >= 3004) {

            hr = ((fnDllGetClaimsToken19)g_rdclientax.DllGetClaimsToken)(
                clientAddress,
                claimsHint,
                userNameHint,
                userDomainHint,
                uiSilentRetrievalMode,
                allowCredPrompt,
                parentWindow,
                claimsToken,
                actualAuthority,
                actualUserName,
                position,
                windowTitle,
                logonCertAuthority,
                resultMsg,
                avdActivityId,
                isAcquiredSilently,
                isRetriableError,
                invalidateCache,
                resourceAppId);
        }
        else if (version >= 2606) {
            hr = ((fnDllGetClaimsToken18)g_rdclientax.DllGetClaimsToken)(
                clientAddress,
                claimsHint,
                userNameHint,
                userDomainHint,
                uiSilentRetrievalMode,
                allowCredPrompt,
                parentWindow,
                claimsToken,
                actualAuthority,
                actualUserName,
                position,
                windowTitle,
                logonCertAuthority,
                resultMsg,
                avdActivityId,
                isAcquiredSilently,
                isRetriableError,
                resourceAppId);
        }
        else {
            hr = ((fnDllGetClaimsToken17)g_rdclientax.DllGetClaimsToken)(
                clientAddress,
                claimsHint,
                userNameHint,
                userDomainHint,
                uiSilentRetrievalMode,
                allowCredPrompt,
                parentWindow,
                claimsToken,
                actualAuthority,
                actualUserName,
                position,
                windowTitle,
                logonCertAuthority,
                resultMsg,
                avdActivityId,
                isAcquiredSilently,
                isRetriableError);
        }
    }
    else {
        // this function is never called in mstscax.dll
    }

    return hr;
}

HRESULT DllLogoffClaimsToken(BSTR claimsHint, ...)
{
    HRESULT hr = E_UNEXPECTED;

    MsRdpEx_LogPrint(DEBUG, "DllLogoffClaimsToken");

    va_list vl;
    va_start(vl, claimsHint);

    if (g_IsOOBClient) {
        DWORD version = g_rdclientax.tscCtlVer;

        if (version >= 3004) {
            BSTR clientId = va_arg(vl, BSTR);
            BSTR username = va_arg(vl, BSTR);
            hr = ((fnDllLogoffClaimsToken3)g_rdclientax.DllGetClaimsToken)(claimsHint, clientId, username);
        }
        else {
            BSTR clientId = va_arg(vl, BSTR);
            hr = ((fnDllLogoffClaimsToken2)g_rdclientax.DllGetClaimsToken)(claimsHint, clientId);
        }
    }
    else {
        // this function is never called in mstscax.dll
        hr = ((fnDllLogoffClaimsToken1)g_rdclientax.DllGetClaimsToken)(claimsHint);
    }

    va_end(vl);

    return hr;
}

HRESULT MsRdpEx_LogoffClaimsToken(BSTR claimsHint, BSTR clientId, BSTR username)
{
    HRESULT hr = E_UNEXPECTED;

    MsRdpEx_LogPrint(DEBUG, "MsRdpEx_LogoffClaimsToken");

    if (g_IsOOBClient) {
        DWORD version = g_rdclientax.tscCtlVer;

        if (version >= 3004) {
            hr = ((fnDllLogoffClaimsToken3)g_rdclientax.DllGetClaimsToken)(claimsHint, clientId, username);
        }
        else {
            hr = ((fnDllLogoffClaimsToken2)g_rdclientax.DllGetClaimsToken)(claimsHint, clientId);
        }
    }
    else {
        // this function is never called in mstscax.dll
    }

    return hr;
}

HRESULT DllCancelAuthentication()
{
    HRESULT hr = E_UNEXPECTED;

    MsRdpEx_LogPrint(DEBUG, "DllCancelAuthentication");

    if (g_IsOOBClient) {
        hr = g_rdclientax.DllCancelAuthentication();
    }
    else {
        hr = g_mstscax.DllCancelAuthentication();
    }

    return hr;
}

HRESULT MsRdpEx_CancelAuthentication()
{
    return DllCancelAuthentication();
}

HRESULT DllDeleteSavedCreds(BSTR workspaceId, BSTR username)
{
    HRESULT hr = E_UNEXPECTED;

    MsRdpEx_LogPrint(DEBUG, "DllDeleteSavedCreds");

    if (g_IsOOBClient) {
        hr = g_rdclientax.DllDeleteSavedCreds(workspaceId, username);
    }
    else {
        hr = g_mstscax.DllDeleteSavedCreds(workspaceId, username);
    }

    return hr;
}

HRESULT MsRdpEx_DeleteSavedCreds(BSTR workspaceId, BSTR username)
{
    return DllDeleteSavedCreds(workspaceId, username);
}

HRESULT DllPreCleanUp()
{
    uint64_t status = S_OK;

    MsRdpEx_LogPrint(DEBUG, "DllPreCleanUp");

    if (g_IsOOBClient) {
        status = g_rdclientax.DllPreCleanUp();
    }

    return status;
}

HRESULT MsRdpEx_PreCleanUp()
{
    return DllPreCleanUp();
}

bool CDECL MsRdpEx_UsePrivateAxLayout()
{
    bool usePrivateAxLayout = true;
    char* axBackend = MsRdpEx_GetEnv("MSRDPEX_AX_BACKEND");
    char* axDll = NULL;

    if (axBackend)
    {
        if (MsRdpEx_StringIEquals(axBackend, "public"))
            usePrivateAxLayout = false;
    }
    else
    {
        axDll = MsRdpEx_GetEnv("MSRDPEX_MSTSCAX_DLL");

        if (axDll &&
            MsRdpEx_StringIEquals(MsRdpEx_FileBase(axDll), "ironrdpax.dll"))
        {
            usePrivateAxLayout = false;
        }
    }

    free(axDll);
    free(axBackend);
    return usePrivateAxLayout;
}

bool MsRdpEx_DetectClientProcess(bool* pIsOOBClient)
{
    char moduleFilePath[MSRDPEX_MAX_PATH] = { 0 };

    *pIsOOBClient = false;

    if (!GetModuleFileNameA(NULL, moduleFilePath, MSRDPEX_MAX_PATH))
        return false;

    const char* moduleFileName = MsRdpEx_FileBase(moduleFilePath);

    if (MsRdpEx_StringIEquals(moduleFileName, "mstsc.exe")) {
        *pIsOOBClient = false;
        return true;
    }
    else if (MsRdpEx_StringIEquals(moduleFileName, "msrdc.exe")) {
        *pIsOOBClient = true;
        return true;
    }

    return false;
}

static bool g_IsLoaded = false;

bool MsRdpEx_GetAxHookEnabled()
{
    AcquireSRWLockShared(&g_AxHooksLock);
    bool axHookEnabled = g_AxHookEnabled;
    ReleaseSRWLockShared(&g_AxHooksLock);
    return axHookEnabled;
}

void MsRdpEx_SetAxHookEnabled(bool axHookEnabled)
{
    LONG err = NO_ERROR;

    AcquireSRWLockExclusive(&g_AxHooksLock);

    if (g_IsLoaded && (axHookEnabled == g_AxHookEnabled))
    {
        ReleaseSRWLockExclusive(&g_AxHooksLock);
        return;
    }

    if (g_AxHooksDeferred)
    {
        // mstsc.exe only needs loader redirection for IronRDP; it does not need the full API hooks.
        if (g_IsIronRdpClient)
            err = axHookEnabled ? MsRdpEx_AttachLoaderHooks() : MsRdpEx_DetachLoaderHooks();

        if (err == NO_ERROR)
            g_AxHookEnabled = axHookEnabled;
        else
            MsRdpEx_LogPrint(ERROR, "Failed to change hook state: %ld", err);

        ReleaseSRWLockExclusive(&g_AxHooksLock);
        return;
    }

    if (axHookEnabled)
    {
        err = MsRdpEx_AttachHooks();
    }
    else
    {
        err = MsRdpEx_DetachHooks();
    }

    if (err != NO_ERROR)
    {
        MsRdpEx_LogPrint(ERROR, "Failed to change hook state: %ld", err);
        ReleaseSRWLockExclusive(&g_AxHooksLock);
        return;
    }

    g_AxHookEnabled = axHookEnabled;
    ReleaseSRWLockExclusive(&g_AxHooksLock);
}

static void MsRdpEx_EnsureAxHooksForMicrosoftAx()
{
    AcquireSRWLockExclusive(&g_AxHooksLock);

    if (!g_AxHooksDeferred)
    {
        ReleaseSRWLockExclusive(&g_AxHooksLock);
        return;
    }

    if (!g_AxHookEnabled || MsRdpEx_AreHooksAttached())
    {
        g_AxHooksDeferred = false;
        ReleaseSRWLockExclusive(&g_AxHooksLock);
        return;
    }

    MsRdpEx_LogPrint(DEBUG, "Attaching deferred API hooks for a Microsoft RDP ActiveX");

    LONG err = MsRdpEx_AttachHooks();
    g_AxHooksDeferred = false;

    if (err != NO_ERROR)
    {
        MsRdpEx_LogPrint(ERROR, "Failed to attach deferred hooks: %ld", err);
        g_AxHookEnabled = false;
    }

    ReleaseSRWLockExclusive(&g_AxHooksLock);
}

static bool MsRdpEx_IsIronRdpAxSelected()
{
    char* axName = NULL;
    char* axPath = NULL;

    if (g_IsClientProcess)
    {
        if (!g_IsOOBClient)
            axPath = MsRdpEx_GetIronRdpAxPath(NULL);
    }
    else
    {
        axName = MsRdpEx_GetEnv("MSRDPEX_AXNAME");
        axPath = MsRdpEx_GetIronRdpAxPath(axName);
    }

    bool selected = (axPath != NULL);

    free(axPath);
    free(axName);
    return selected;
}

void MsRdpEx_Load()
{
    bool axHookEnabled;

    if (g_IsLoaded)
        return;

    g_IsClientProcess = MsRdpEx_DetectClientProcess(&g_IsOOBClient);

    MsRdpEx_GetGatewayIsolationEnabled(); // Capture the optional override once at DLL startup.
    axHookEnabled = MsRdpEx_GetEnvBool("MSRDPEX_HOOK_ENABLED", true);

    MsRdpEx_InitPaths(MSRDPEX_ALL_PATHS);

    MsRdpEx_LogOpen();
    MsRdpEx_ProfilingInit();

    // IronRDP implements the MsRdpEx features natively: don't hook the process for it.
    // In mstsc.exe, only the mstscax.dll load is redirected (see MsRdpEx_AttachLoaderHooks).
    g_AxHooksDeferred = MsRdpEx_IsIronRdpAxSelected();
    g_IsIronRdpClient = g_IsClientProcess && !g_IsOOBClient && g_AxHooksDeferred;

    if (g_IsClientProcess) {
        if (g_IsOOBClient) {
            MsRdpEx_rdclientax_Init(&g_rdclientax);
        }
        else {
            MsRdpEx_mstscax_Init(&g_mstscax);
        }
    }

    if (g_AxHooksDeferred) {
        MsRdpEx_LogPrint(DEBUG, "IronRDP ActiveX selected: Microsoft ActiveX API hooks are not attached");
        g_AxHookEnabled = axHookEnabled;

        if (g_IsIronRdpClient && axHookEnabled) {
            LONG err = MsRdpEx_AttachLoaderHooks();

            if (err != NO_ERROR)
                MsRdpEx_LogPrint(ERROR, "Failed to attach mstscax.dll loader hooks: %ld", err);
        }
    }
    else {
        MsRdpEx_SetAxHookEnabled(axHookEnabled);
    }

    g_IsLoaded = true;
}

static void MsRdpEx_Unload(bool processTerminating)
{
    if (processTerminating)
        return;

    AcquireSRWLockExclusive(&g_AxHooksLock);

    if (!g_IsLoaded)
    {
        ReleaseSRWLockExclusive(&g_AxHooksLock);
        return;
    }

    MsRdpEx_DetachHooks();
    MsRdpEx_DetachLoaderHooks();

    MsRdpEx_mstscax_Uninit(&g_mstscax);
    MsRdpEx_rdclientax_Uninit(&g_rdclientax);
    MsRdpEx_ironrdpax_Uninit(&g_ironrdpax);

    MsRdpEx_LogClose();

    g_AxHooksDeferred = false;
    g_IsIronRdpClient = false;
    g_IsLoaded = false;
    ReleaseSRWLockExclusive(&g_AxHooksLock);
}

void MsRdpEx_Unload()
{
    MsRdpEx_Unload(false);
}

BOOL WINAPI DllMain(HMODULE hModule, DWORD dwReason, LPVOID reserved)
{
    if (DetourIsHelperProcess()) {
        return TRUE;
    }

    switch (dwReason) 
    { 
        case DLL_PROCESS_ATTACH:
            g_hModule = hModule;
            DisableThreadLibraryCalls(hModule);
            MsRdpEx_Load();
            break;

        case DLL_PROCESS_DETACH:
            // Terminated threads may still own the gateway binding lock.
            if (reserved)
                MsRdpEx_GatewayIsolationPrepareForProcessExit();
            MsRdpEx_Unload(reserved != NULL);
            break;

        case DLL_THREAD_ATTACH:
            break;

        case DLL_THREAD_DETACH:
            break;
    }

    return TRUE;
}
