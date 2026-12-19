
#include <MsRdpEx/RdpInstance.h>

#include <new>

#include <MsRdpEx/Memory.h>
#include <MsRdpEx/ArrayList.h>
#include <MsRdpEx/Environment.h>

#include "TSObjects.h"
#include "ComHelpers.h"
#include "CursorOverlay.h"
#include "MsRdpClient.h"
#include "RdpInstanceInternal.h"

extern "C" const GUID IID_IMsRdpExInstance;
extern "C" const GUID IID_IMsRdpExFrameSource;

MsRdpEx_WTSPluginReference::MsRdpEx_WTSPluginReference(IUnknown* plugin) : m_plugin(plugin) {}

IUnknown* MsRdpEx_WTSPluginReference::Get() const
{
    return m_plugin;
}

void MsRdpEx_WTSPluginReference::AddRef()
{
    InterlockedIncrement(&m_refCount);
}

void MsRdpEx_WTSPluginReference::Release()
{
    if (InterlockedDecrement(&m_refCount) == 0) {
        IUnknown* plugin = m_plugin;
        delete this;
        plugin->Release();
    }
}

class CMsRdpExInstance : public IMsRdpExInstance
{
public:
    CMsRdpExInstance(CMsRdpClient* pMsRdpClient)
    {
        m_refCount = 1;
        m_pMsRdpClient = pMsRdpClient;
        m_CursorOverlay = MsRdpEx_CursorOverlay_New();
        MsRdpEx_GuidGenerate(&m_sessionId);

        char sessionId[MSRDPEX_GUID_STRING_SIZE];
        MsRdpEx_GuidBinToStr((GUID*)&m_sessionId, sessionId, 0);
        MsRdpEx_LogPrint(DEBUG, "CMsRdpExInstance SessionId: %s", sessionId);
    }

    ~CMsRdpExInstance()
    {
        // Plugin Release may call back into the getter or setter.
        AcquireSRWLockExclusive(&m_WTSPluginLock);
        m_WTSPluginClosing = true;
        MsRdpEx_WTSPluginReference* plugin = m_WTSPlugin;
        m_WTSPlugin = NULL;
        ReleaseSRWLockExclusive(&m_WTSPluginLock);

        if (m_hOutputPresenterWnd)
            KillTimer(m_hOutputPresenterWnd, MsRdpEx_Instance_GetHardwareCaptureWatchdogTimerId());

        if (m_CursorOverlay) {
            MsRdpEx_CursorOverlay_Free(m_CursorOverlay);
            m_CursorOverlay = NULL;
        }

        MsRdpEx_OutputMirror* outputMirror = (MsRdpEx_OutputMirror*)
            InterlockedExchangePointer((PVOID*)&m_OutputMirror, NULL);
        if (outputMirror) {
            MsRdpEx_OutputMirror_Free(outputMirror);
        }

        if (m_pMsRdpExtendedSettings) {
            m_pMsRdpExtendedSettings->Release();
        }

        if (plugin)
            plugin->Release();
    }

    // IUnknown interface
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(
        REFIID riid,
        LPVOID* ppvObject
    )
    {
        HRESULT hr = E_NOINTERFACE;
        ULONG refCount = m_refCount;
        char iid[MSRDPEX_GUID_STRING_SIZE];
        MsRdpEx_GuidBinToStr((GUID*)&riid, iid, 0);

        if (!ppvObject) {
            return E_INVALIDARG;
        }

        *ppvObject = NULL;  // Initialize to NULL for safety

        if (riid == IID_IUnknown)
        {
            *ppvObject = (LPVOID)((IUnknown*)this);
            refCount = InterlockedIncrement(&m_refCount);
            hr = S_OK;
        }
        else if (riid == IID_IMsRdpExInstance)
        {
            *ppvObject = (LPVOID)((IMsRdpExInstance*)this);
            refCount = InterlockedIncrement(&m_refCount);
            hr = S_OK;
        }

        MsRdpEx_LogPrint(DEBUG, "CMsRdpExInstance::QueryInterface(%s) = 0x%08X, %d", iid, hr, refCount);

        return hr;
    }

    ULONG STDMETHODCALLTYPE AddRef()
    {
        ULONG refCount = InterlockedIncrement(&m_refCount);
        MsRdpEx_LogPrint(DEBUG, "CMsRdpExInstance::AddRef() = %d", refCount);
        return refCount;
    }

    ULONG STDMETHODCALLTYPE Release()
    {
        ULONG refCount = InterlockedDecrement(&m_refCount);

        MsRdpEx_LogPrint(DEBUG, "CMsRdpExInstance::Release() = %d", refCount);

        if (refCount == 0)
        {
            delete this;
            return 0;
        }

        return refCount;
    }

    // IMsRdpExInstance
public:
    HRESULT STDMETHODCALLTYPE GetSessionId(GUID* pSessionId)
    {
        MsRdpEx_GuidCopy(pSessionId, &m_sessionId);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetRdpClient(LPVOID* ppvObject)
    {
        IUnknown* pMsRdpClient = (IUnknown*)m_pMsRdpClient;
        *ppvObject = (void*)m_pMsRdpClient;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetOutputMirrorObject(LPVOID* ppvObject)
    {
        *ppvObject = GetOutputMirror();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetOutputMirrorObject(LPVOID pvObject)
    {
        InterlockedExchangePointer((PVOID*)&m_OutputMirror, pvObject);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetOutputMirrorEnabled(bool* outputMirrorEnabled)
    {
        if (!m_pMsRdpExtendedSettings)
            return E_UNEXPECTED;

        *outputMirrorEnabled = m_pMsRdpExtendedSettings->GetOutputMirrorEnabled();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetOutputMirrorEnabled(bool outputMirrorEnabled)
    {
        if (!m_pMsRdpExtendedSettings)
            return E_UNEXPECTED;

        VARIANT propValue;
        VariantInitBool(&propValue, outputMirrorEnabled);
        bstr_t propName = _com_util::ConvertStringToBSTR("OutputMirrorEnabled");
        m_pMsRdpExtendedSettings->put_Property(propName, &propValue);

        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetVideoRecordingEnabled(bool* videoRecordingEnabled)
    {
        if (!m_pMsRdpExtendedSettings)
            return E_UNEXPECTED;

        *videoRecordingEnabled = m_pMsRdpExtendedSettings->GetVideoRecordingEnabled();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetVideoRecordingEnabled(bool videoRecordingEnabled)
    {
        if (!m_pMsRdpExtendedSettings)
            return E_UNEXPECTED;

        VARIANT propValue;
        VariantInitBool(&propValue, videoRecordingEnabled);
        bstr_t propName = _com_util::ConvertStringToBSTR("VideoRecordingEnabled");
        m_pMsRdpExtendedSettings->put_Property(propName, &propValue);

        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetDumpBitmapUpdates(bool* dumpBitmapUpdates)
    {
        if (!m_pMsRdpExtendedSettings)
            return E_UNEXPECTED;

        *dumpBitmapUpdates = m_pMsRdpExtendedSettings->GetDumpBitmapUpdates();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetDumpBitmapUpdates(bool dumpBitmapUpdates)
    {
        if (!m_pMsRdpExtendedSettings)
            return E_UNEXPECTED;

        VARIANT propValue;
        VariantInitBool(&propValue, dumpBitmapUpdates);
        bstr_t propName = _com_util::ConvertStringToBSTR("DumpBitmapUpdates");
        m_pMsRdpExtendedSettings->put_Property(propName, &propValue);

        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetCorePropsRawPtr(LPVOID* ppCorePropsRaw)
    {
        *ppCorePropsRaw = m_pCorePropsRaw;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetCorePropsRawPtr(LPVOID pCorePropsRaw)
    {
        m_pCorePropsRaw = (ITSPropertySet*) pCorePropsRaw;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE AttachInputWindow(HWND hInputWnd, void* pUserData)
    {
        m_hInputCaptureWnd = hInputWnd;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetInputWindow(HWND* phInputCaptureWnd)
    {
        *phInputCaptureWnd = m_hInputCaptureWnd;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE AttachOutputWindow(HWND hOutputWnd, void* pUserData)
    {
        m_hOutputPresenterWnd = hOutputWnd;
        if (m_GdiReconnectPending != 0 &&
            !PostMessage(hOutputWnd, MsRdpEx_Instance_GetGdiReconnectMessage(), 0, 0))
        {
            InterlockedExchange(&m_GdiReconnectPending, 0);
            return HRESULT_FROM_WIN32(GetLastError());
        }

        if (m_HardwareCaptureWatchdogPending != 0 &&
            !SetTimer(hOutputWnd, MsRdpEx_Instance_GetHardwareCaptureWatchdogTimerId(), 5000, NULL))
        {
            InterlockedExchange(&m_HardwareCaptureWatchdogPending, 0);
            return HRESULT_FROM_WIN32(GetLastError());
        }

        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetOutputWindow(HWND* phOutputPresenterWnd)
    {
        *phOutputPresenterWnd = m_hOutputPresenterWnd;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE AttachTscShellContainerWindow(HWND hTscShellContainerWnd)
    {
        m_hTscShellContainerWnd = hTscShellContainerWnd;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetTscShellContainerWindow(HWND* phTscShellContainerWnd)
    {
        *phTscShellContainerWnd = m_hTscShellContainerWnd;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE AttachExtendedSettings(CMsRdpExtendedSettings* pExtendedSettings)
    {
        m_pMsRdpExtendedSettings = pExtendedSettings;
        m_pMsRdpExtendedSettings->AddRef();
        return S_OK;
    }

    bool STDMETHODCALLTYPE GetExtendedSettings(CMsRdpExtendedSettings** ppExtendedSettings)
    {
        *ppExtendedSettings = m_pMsRdpExtendedSettings;
        return m_pMsRdpExtendedSettings ? true : false;
    }

    bool STDMETHODCALLTYPE GetShadowBitmap(HDC* phDC, HBITMAP* phBitmap, uint8_t** pBitmapData,
        uint32_t* pBitmapWidth, uint32_t* pBitmapHeight, uint32_t* pBitmapStep)
    {
        MsRdpEx_OutputMirror* outputMirror = GetOutputMirror();

        if (!outputMirror)
            return false;

        return MsRdpEx_OutputMirror_GetShadowBitmap(outputMirror,
            phDC, phBitmap, pBitmapData, pBitmapWidth, pBitmapHeight, pBitmapStep);
    }

    void STDMETHODCALLTYPE LockShadowBitmap()
    {
        MsRdpEx_OutputMirror* outputMirror = GetOutputMirror();

        if (!outputMirror)
            return;

        MsRdpEx_OutputMirror_Lock(outputMirror);

        // RDM reads the shadow bitmap between Lock and Unlock (RdpAxThumbnailManager), so draw the
        // cursor now and undo it in Unlock - that read is what carries the cursor into RDM's recording.
        if (m_CursorOverlay && IsCursorOverlayEnabled())
            MsRdpEx_CursorOverlay_Composite(m_CursorOverlay, outputMirror, m_hInputCaptureWnd, m_hOutputPresenterWnd);
    }

    void STDMETHODCALLTYPE UnlockShadowBitmap()
    {
        MsRdpEx_OutputMirror* outputMirror = GetOutputMirror();

        if (!outputMirror)
            return;

        if (m_CursorOverlay)
            MsRdpEx_CursorOverlay_Restore(m_CursorOverlay, outputMirror);

        MsRdpEx_OutputMirror_Unlock(outputMirror);
    }

    void STDMETHODCALLTYPE GetLastMousePosition(int32_t* posX, int32_t* posY)
    {
        *posX = m_LastMousePosX;
        *posY = m_LastMousePosY;
    }

    void STDMETHODCALLTYPE SetLastMousePosition(int32_t posX, int32_t posY)
    {
        m_LastMousePosX = posX;
        m_LastMousePosY = posY;
    }

    void STDMETHODCALLTYPE SetCursor(HCURSOR cursor)
    {
        if (!m_CursorOverlay || !IsCursorOverlayEnabled())
            return;

        if (MsRdpEx_CursorOverlay_SetShape(m_CursorOverlay, cursor))
            EmitCursorFrame();
    }

    void STDMETHODCALLTYPE UpdateCursorPosition(int32_t posX, int32_t posY)
    {
        if (!m_CursorOverlay || !IsCursorOverlayEnabled())
            return;

        if (MsRdpEx_CursorOverlay_SetPosition(m_CursorOverlay, posX, posY, true))
            EmitCursorFrame();
    }

    void STDMETHODCALLTYPE HideCursor()
    {
        if (!m_CursorOverlay || !IsCursorOverlayEnabled())
            return;

        if (MsRdpEx_CursorOverlay_SetPosition(
            m_CursorOverlay, m_LastMousePosX, m_LastMousePosY, false))
        {
            EmitCursorFrame();
        }
    }

    void STDMETHODCALLTYPE DumpFrameWithCursor()
    {
        MsRdpEx_OutputMirror* outputMirror = GetOutputMirror();
        if (!outputMirror)
            return;

        if (m_CursorOverlay && IsCursorOverlayEnabled())
            MsRdpEx_CursorOverlay_DumpFrame(
                m_CursorOverlay, outputMirror,
                m_hInputCaptureWnd, m_hOutputPresenterWnd);
        else
            MsRdpEx_OutputMirror_DumpFrame(outputMirror);
    }

    bool RequestGdiReconnect()
    {
        if (InterlockedCompareExchange(&m_GdiReconnectPending, 1, 0) != 0)
            return true;

        const UINT message = MsRdpEx_Instance_GetGdiReconnectMessage();
        if (!message)
        {
            InterlockedExchange(&m_GdiReconnectPending, 0);
            return false;
        }

        if (!m_hOutputPresenterWnd)
            return true;

        if (!PostMessage(m_hOutputPresenterWnd, message, 0, 0))
        {
            InterlockedExchange(&m_GdiReconnectPending, 0);
            return false;
        }

        return true;
    }

    bool ArmHardwareCaptureWatchdog()
    {
        InterlockedExchange(&m_HardwareCaptureFrameReceived, 0);
        InterlockedExchange(&m_GdiReconnectAttempts, 0);

        if (InterlockedCompareExchange(&m_HardwareCaptureWatchdogPending, 1, 0) != 0)
            return true;

        if (!m_hOutputPresenterWnd)
            return true;

        if (!SetTimer(m_hOutputPresenterWnd,
                MsRdpEx_Instance_GetHardwareCaptureWatchdogTimerId(), 5000, NULL))
        {
            InterlockedExchange(&m_HardwareCaptureWatchdogPending, 0);
            return false;
        }

        return true;
    }

    void HandleHardwareCaptureWatchdog()
    {
        if (m_hOutputPresenterWnd)
            KillTimer(m_hOutputPresenterWnd, MsRdpEx_Instance_GetHardwareCaptureWatchdogTimerId());

        if (InterlockedExchange(&m_HardwareCaptureWatchdogPending, 0) == 0 ||
            InterlockedCompareExchange(&m_HardwareCaptureFrameReceived, 0, 0) != 0)
        {
            return;
        }

        MsRdpEx_LogPrint(ERROR,
            "D3D11 capture did not produce a frame within the watchdog interval");
        RequestGdiReconnect();
    }

    void DisarmHardwareCaptureWatchdog()
    {
        if (m_hOutputPresenterWnd)
            KillTimer(m_hOutputPresenterWnd,
                MsRdpEx_Instance_GetHardwareCaptureWatchdogTimerId());

        InterlockedExchange(&m_HardwareCaptureWatchdogPending, 0);
        InterlockedExchange(&m_HardwareCaptureFrameReceived, 0);
        InterlockedExchange(&m_GdiReconnectPending, 0);
    }

    void NotifyOutputFrame()
    {
        InterlockedExchange(&m_HardwareCaptureFrameReceived, 1);

        if (InterlockedExchange(&m_HardwareCaptureWatchdogPending, 0) != 0 &&
            m_hOutputPresenterWnd)
        {
            KillTimer(m_hOutputPresenterWnd,
                MsRdpEx_Instance_GetHardwareCaptureWatchdogTimerId());
        }
    }

    void ReconnectUsingGdi()
    {
        if (InterlockedExchange(&m_GdiReconnectPending, 0) == 0 ||
            !m_pMsRdpClient || !m_pMsRdpExtendedSettings)
        {
            return;
        }

        if (InterlockedCompareExchange(&m_GdiReconnectAttempts, 1, 0) != 0)
        {
            MsRdpEx_LogPrint(ERROR,
                "Skipping repeated DirectX capture fallback reconnect");
            return;
        }

        VARIANT enableHardwareMode;
        bstr_t enableHardwareModeName =
            _com_util::ConvertStringToBSTR("EnableHardwareMode");
        VariantInit(&enableHardwareMode);
        enableHardwareMode.vt = VT_BOOL;
        enableHardwareMode.boolVal = VARIANT_FALSE;
        HRESULT hr = m_pMsRdpExtendedSettings->put_Property(
            enableHardwareModeName, &enableHardwareMode);
        VariantClear(&enableHardwareMode);

        if (FAILED(hr))
        {
            MsRdpEx_LogPrint(ERROR,
                "Could not disable hardware presentation for DirectX capture fallback: 0x%08X",
                hr);
            return;
        }

        hr = MsRdpEx_CMsRdpClient_ReconnectInGdiMode(m_pMsRdpClient);
        if (FAILED(hr))
        {
            MsRdpEx_LogPrint(ERROR,
                "Could not reconnect with GDI presentation after DirectX capture failure: 0x%08X",
                hr);
        }
    }

private:
    MsRdpEx_OutputMirror* GetOutputMirror()
    {
        return (MsRdpEx_OutputMirror*)InterlockedCompareExchangePointer(
            (PVOID*)&m_OutputMirror, NULL, NULL);
    }

    bool IsCursorOverlayEnabled()
    {
        return m_pMsRdpExtendedSettings && m_pMsRdpExtendedSettings->GetVideoRecordingCursor();
    }

    void EmitCursorFrame()
    {
        MsRdpEx_OutputMirror* outputMirror = GetOutputMirror();
        if (!outputMirror || !IsCursorOverlayEnabled())
            return;

        bool outputMirrorEnabled = false;
        if (FAILED(GetOutputMirrorEnabled(&outputMirrorEnabled)) || !outputMirrorEnabled)
            return;

        MsRdpEx_OutputMirror_Lock(outputMirror);
        MsRdpEx_CursorOverlay_DumpFrame(
            m_CursorOverlay, outputMirror,
            m_hInputCaptureWnd, m_hOutputPresenterWnd);
        MsRdpEx_OutputMirror_Unlock(outputMirror);
    }

public:
    HRESULT STDMETHODCALLTYPE GetWTSPluginObject(LPVOID* ppvObject)
    {
        AcquireSRWLockShared(&m_WTSPluginLock);
        *ppvObject = m_WTSPlugin ? m_WTSPlugin->Get() : NULL;
        ReleaseSRWLockShared(&m_WTSPluginLock);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetWTSPluginObject(LPVOID pvObject)
    {
        MsRdpEx_WTSPluginReference* replacement = NULL;
        if (pvObject) {
            replacement = new (std::nothrow) MsRdpEx_WTSPluginReference((IUnknown*)pvObject);
            if (!replacement)
                return E_OUTOFMEMORY;
        }

        AcquireSRWLockExclusive(&m_WTSPluginLock);
        if (m_WTSPluginClosing) {
            ReleaseSRWLockExclusive(&m_WTSPluginLock);
            delete replacement; // Failure leaves the incoming COM reference with the caller.
            return E_UNEXPECTED;
        }
        MsRdpEx_WTSPluginReference* previous = m_WTSPlugin;
        m_WTSPlugin = replacement;
        ReleaseSRWLockExclusive(&m_WTSPluginLock);
        if (previous)
            previous->Release();
        return S_OK;
    }

    MsRdpEx_WTSPluginReference* AcquireWTSPluginObject()
    {
        AcquireSRWLockShared(&m_WTSPluginLock);
        MsRdpEx_WTSPluginReference* plugin = m_WTSPlugin;
        if (plugin)
            plugin->AddRef();
        ReleaseSRWLockShared(&m_WTSPluginLock);
        return plugin;
    }

public:
    GUID m_sessionId;
    ULONG m_refCount;
    CMsRdpClient* m_pMsRdpClient = NULL;
    HWND m_hInputCaptureWnd = NULL;
    HWND m_hOutputPresenterWnd = NULL;
    HWND m_hTscShellContainerWnd = NULL;
    MsRdpEx_CursorOverlay* m_CursorOverlay = NULL;
    MsRdpEx_OutputMirror* m_OutputMirror = NULL;
    ITSPropertySet* m_pCorePropsRaw = NULL;
    CMsRdpExtendedSettings* m_pMsRdpExtendedSettings = NULL;
    int32_t m_LastMousePosX = 0;
    int32_t m_LastMousePosY = 0;
    MsRdpEx_WTSPluginReference* m_WTSPlugin = NULL;
    SRWLOCK m_WTSPluginLock = SRWLOCK_INIT;
    bool m_WTSPluginClosing = false;
    LONG m_GdiReconnectPending = 0;
    LONG m_GdiReconnectAttempts = 0;
    LONG m_HardwareCaptureFrameReceived = 0;
    LONG m_HardwareCaptureWatchdogPending = 0;
};

CMsRdpExInstance* CMsRdpExInstance_New(CMsRdpClient* pMsRdpClient)
{
    CMsRdpExInstance* instance = new CMsRdpExInstance(pMsRdpClient);
    return instance;
}

UINT MsRdpEx_Instance_GetGdiReconnectMessage()
{
    static const UINT message = RegisterWindowMessageW(
        L"MsRdpEx.GdiReconnect.7E14CFC3-4C24-466B-AC8A-7C1A45D4F5AB");
    return message;
}

UINT_PTR MsRdpEx_Instance_GetHardwareCaptureWatchdogTimerId()
{
    return 0x7E14;
}

bool MsRdpEx_Instance_RequestGdiReconnect(IMsRdpExInstance* instance)
{
    return instance && ((CMsRdpExInstance*)instance)->RequestGdiReconnect();
}

bool MsRdpEx_Instance_ArmHardwareCaptureWatchdog(IMsRdpExInstance* instance)
{
    return instance && ((CMsRdpExInstance*)instance)->ArmHardwareCaptureWatchdog();
}

void MsRdpEx_Instance_DisarmHardwareCaptureWatchdog(IMsRdpExInstance* instance)
{
    if (instance)
        ((CMsRdpExInstance*)instance)->DisarmHardwareCaptureWatchdog();
}

void MsRdpEx_Instance_HandleHardwareCaptureWatchdog(IMsRdpExInstance* instance)
{
    if (instance)
        ((CMsRdpExInstance*)instance)->HandleHardwareCaptureWatchdog();
}

void MsRdpEx_Instance_NotifyOutputFrame(IMsRdpExInstance* instance)
{
    if (instance)
        ((CMsRdpExInstance*)instance)->NotifyOutputFrame();
}

void MsRdpEx_Instance_ReconnectUsingGdi(IMsRdpExInstance* instance)
{
    if (instance)
        ((CMsRdpExInstance*)instance)->ReconnectUsingGdi();
}

struct _MsRdpEx_OutputMirrorCapture
{
    IMsRdpExInstance* instance;
    IMsRdpExFrameSource* frameSource;
    DWORD ownerThreadId;
};

HRESULT STDAPICALLTYPE MsRdpEx_OutputMirrorCapture_Create(
    IUnknown* pInstance,
    MsRdpEx_OutputMirrorCapture** ppCapture)
{
    if (!pInstance || !ppCapture)
        return E_INVALIDARG;

    *ppCapture = NULL;

    IMsRdpExInstance* instance = NULL;
    HRESULT hr = pInstance->QueryInterface(
        IID_IMsRdpExInstance, (void**)&instance);
    if (FAILED(hr))
        return hr;

    MsRdpEx_OutputMirrorCapture* capture =
        new (std::nothrow) MsRdpEx_OutputMirrorCapture();
    if (!capture)
    {
        instance->Release();
        return E_OUTOFMEMORY;
    }

    capture->instance = instance;
    capture->frameSource = NULL;
    capture->ownerThreadId = GetCurrentThreadId();

    // Native implementations (ironrdpax.dll) have no MsRdpEx output mirror: query their
    // frame counter here, on the owning apartment, so the capture thread never calls QueryInterface.
    LPVOID outputMirror = NULL;
    if (FAILED(instance->GetOutputMirrorObject(&outputMirror)) || !outputMirror)
    {
        if (FAILED(pInstance->QueryInterface(IID_IMsRdpExFrameSource, (void**)&capture->frameSource)))
            capture->frameSource = NULL;
    }

    *ppCapture = capture;
    return S_OK;
}

uint32_t STDAPICALLTYPE MsRdpEx_OutputMirrorCapture_GetFrameVersion(
    MsRdpEx_OutputMirrorCapture* pCapture)
{
    if (!pCapture || !pCapture->instance)
        return 0;

    if (pCapture->frameSource)
        return pCapture->frameSource->GetFrameVersion();

    MsRdpEx_OutputMirror* outputMirror = NULL;
    if (FAILED(pCapture->instance->GetOutputMirrorObject(
        (LPVOID*)&outputMirror)) || !outputMirror)
    {
        return 0;
    }

    return MsRdpEx_OutputMirror_GetFrameVersion(outputMirror);
}

bool STDAPICALLTYPE MsRdpEx_OutputMirrorCapture_GetShadowBitmap(
    MsRdpEx_OutputMirrorCapture* pCapture,
    HDC* phDC,
    HBITMAP* phBitmap,
    uint8_t** pBitmapData,
    uint32_t* pBitmapWidth,
    uint32_t* pBitmapHeight,
    uint32_t* pBitmapStep)
{
    return pCapture && pCapture->instance &&
        pCapture->instance->GetShadowBitmap(
            phDC, phBitmap, pBitmapData,
            pBitmapWidth, pBitmapHeight, pBitmapStep);
}

void STDAPICALLTYPE MsRdpEx_OutputMirrorCapture_Lock(
    MsRdpEx_OutputMirrorCapture* pCapture)
{
    if (pCapture && pCapture->instance)
        pCapture->instance->LockShadowBitmap();
}

void STDAPICALLTYPE MsRdpEx_OutputMirrorCapture_Unlock(
    MsRdpEx_OutputMirrorCapture* pCapture)
{
    if (pCapture && pCapture->instance)
        pCapture->instance->UnlockShadowBitmap();
}

void STDAPICALLTYPE MsRdpEx_OutputMirrorCapture_Release(
    MsRdpEx_OutputMirrorCapture* pCapture)
{
    if (!pCapture)
        return;

    if (pCapture->ownerThreadId != GetCurrentThreadId())
    {
        MsRdpEx_LogPrint(ERROR,
            "MsRdpEx_OutputMirrorCapture_Release must run on its creating thread");
    }

    if (pCapture->frameSource)
        pCapture->frameSource->Release();
    if (pCapture->instance)
        pCapture->instance->Release();
    delete pCapture;
}

void MsRdpEx_RdpInstance_Free(CMsRdpExInstance* instance)
{
    instance->Release();
}

HRESULT STDAPICALLTYPE MsRdpEx_Instance_SetOutputMirrorEnabled(
    IUnknown* pInstance,
    bool outputMirrorEnabled)
{
    if (!pInstance)
        return E_INVALIDARG;

    IMsRdpExInstance* instance = NULL;
    HRESULT hr = pInstance->QueryInterface(
        IID_IMsRdpExInstance, (void**)&instance);
    if (FAILED(hr))
        return hr;

    hr = instance->SetOutputMirrorEnabled(outputMirrorEnabled);
    instance->Release();
    return hr;
}

HRESULT STDAPICALLTYPE MsRdpEx_Instance_GetInputWindow(
    IUnknown* pInstance,
    HWND* phInputCaptureWnd)
{
    if (!pInstance || !phInputCaptureWnd)
        return E_INVALIDARG;

    *phInputCaptureWnd = NULL;

    IMsRdpExInstance* instance = NULL;
    HRESULT hr = pInstance->QueryInterface(
        IID_IMsRdpExInstance, (void**)&instance);
    if (FAILED(hr))
        return hr;

    hr = instance->GetInputWindow(phInputCaptureWnd);
    instance->Release();
    return hr;
}

typedef struct _MsRdpEx_InstanceManager MsRdpEx_InstanceManager;

struct _MsRdpEx_InstanceManager
{
    MsRdpEx_ArrayList* instances;
};

void MsRdpEx_InstanceManager_Free(MsRdpEx_InstanceManager* ctx);

static int g_RefCount = 0;
static MsRdpEx_InstanceManager* g_InstanceManager = NULL;
static SRWLOCK g_InstanceManagerLock = SRWLOCK_INIT;

bool MsRdpEx_InstanceManager_Add(CMsRdpExInstance* instance)
{
    MsRdpEx_InstanceManager* ctx = g_InstanceManager;

    if (!ctx)
        return false;

    instance->AddRef();
    if (MsRdpEx_ArrayList_Add(ctx->instances, instance) < 0) {
        instance->Release();
        return false;
    }

    return true;
}

bool MsRdpEx_InstanceManager_Remove(CMsRdpExInstance* instance)
{
    MsRdpEx_InstanceManager* ctx = g_InstanceManager;

    if (!ctx || !instance)
        return false;

    if (!MsRdpEx_ArrayList_Remove(ctx->instances, instance, false))
        return false;
    instance->Release();

    return true;
}

CMsRdpExInstance* MsRdpEx_InstanceManager_FindByOutputPresenterHwnd(HWND hWnd)
{
    MsRdpEx_InstanceManager* ctx = g_InstanceManager;

    if (!ctx)
        return NULL;

    bool found = false;
    CMsRdpExInstance* obj = NULL;
    MsRdpEx_ArrayListIt* it = NULL;

    it = MsRdpEx_ArrayList_It(ctx->instances, MSRDPEX_ITERATOR_FLAG_EXCLUSIVE);

    while (!MsRdpEx_ArrayListIt_Done(it))
    {
        obj = (CMsRdpExInstance*)MsRdpEx_ArrayListIt_Next(it);

        found = (obj->m_hOutputPresenterWnd == hWnd) ? true : false;

        if (found)
            break;
    }

    MsRdpEx_ArrayListIt_Finish(it);

    return found ? obj : NULL;
}

IMsRdpExInstance* MsRdpEx_InstanceManager_AcquireByOutputPresenterHwnd(HWND hWnd)
{
    MsRdpEx_InstanceManager* ctx = g_InstanceManager;

    if (!ctx)
        return NULL;

    CMsRdpExInstance* instance = NULL;
    MsRdpEx_ArrayListIt* it = MsRdpEx_ArrayList_It(
        ctx->instances, MSRDPEX_ITERATOR_FLAG_EXCLUSIVE);

    while (!MsRdpEx_ArrayListIt_Done(it))
    {
        CMsRdpExInstance* candidate =
            (CMsRdpExInstance*)MsRdpEx_ArrayListIt_Next(it);

        if (candidate->m_hOutputPresenterWnd == hWnd)
        {
            instance = candidate;
            instance->AddRef();
            break;
        }
    }

    MsRdpEx_ArrayListIt_Finish(it);
    return instance;
}

CMsRdpExInstance* MsRdpEx_InstanceManager_AttachOutputWindow(HWND hOutputWnd, void* pUserData)
{
    if (!MsRdpEx_UsePrivateAxLayout())
        return NULL;

    MsRdpEx_InstanceManager* ctx = g_InstanceManager;

    if (!ctx)
        return NULL;

    size_t maxPtrCount = 200;
    ITSPropertySet* pTSCoreProps = NULL;

    for (int i = 0; i < maxPtrCount; i++) {
        ITSObjectBase** ppTSObject = (ITSObjectBase**)&((size_t*)pUserData)[i];
        if (MsRdpEx_CanReadUnsafePtr(ppTSObject, 8)) {
            ITSObjectBase* pTSObject = *ppTSObject;
            if (MsRdpEx_CanReadUnsafePtr(pTSObject, sizeof(ITSObjectBase))) {
                if (pTSObject->marker == TSOBJECT_MARKER) {
                    MsRdpEx_LogPrint(DEBUG, "COPWnd(%d): 0x%08X name: %s refCount: %d",
                        i, (size_t)pTSObject, pTSObject->name, pTSObject->refCount);

                    if (MsRdpEx_StringEqualsUnsafePtr(pTSObject->name, "CTSPropertySet")) {
                        ITSPropertySet* pTSProps = (ITSPropertySet*)pTSObject;

                        if (!pTSCoreProps && TsPropertyMap_IsCoreProps(pTSProps)) {
                            pTSCoreProps = pTSProps;
                            break;
                        }
                    }
                }
            }
        }
    }

    void* pCorePropsRaw1 = (void*) pTSCoreProps;
    void* pCorePropsRaw2 = NULL;

    if (!pCorePropsRaw1)
        return NULL;

    bool found = false;
    CMsRdpExInstance* obj = NULL;
    MsRdpEx_ArrayListIt* it = NULL;

    it = MsRdpEx_ArrayList_It(ctx->instances, MSRDPEX_ITERATOR_FLAG_EXCLUSIVE);

    while (!MsRdpEx_ArrayListIt_Done(it))
    {
        obj = (CMsRdpExInstance*) MsRdpEx_ArrayListIt_Next(it);

        obj->GetCorePropsRawPtr(&pCorePropsRaw2);

        if (pCorePropsRaw1 == pCorePropsRaw2)
        {
            found = true;
            break;
        }
    }

    MsRdpEx_ArrayListIt_Finish(it);

    if (found) {
        obj->AttachOutputWindow(hOutputWnd, pUserData);
    }

    return found ? obj : NULL;
}

CMsRdpExInstance* MsRdpEx_InstanceManager_FindByInputCaptureHwnd(HWND hWnd)
{
    MsRdpEx_InstanceManager* ctx = g_InstanceManager;

    if (!ctx)
        return NULL;

    bool found = false;
    CMsRdpExInstance* obj = NULL;
    MsRdpEx_ArrayListIt* it = NULL;

    it = MsRdpEx_ArrayList_It(ctx->instances, MSRDPEX_ITERATOR_FLAG_EXCLUSIVE);

    while (!MsRdpEx_ArrayListIt_Done(it))
    {
        obj = (CMsRdpExInstance*)MsRdpEx_ArrayListIt_Next(it);

        found = (obj->m_hInputCaptureWnd == hWnd) ? true : false;

        if (found)
            break;
    }

    MsRdpEx_ArrayListIt_Finish(it);

    return found ? obj : NULL;
}

IMsRdpExInstance* MsRdpEx_InstanceManager_AcquireByInputCaptureHwnd(HWND hWnd)
{
    MsRdpEx_InstanceManager* ctx = g_InstanceManager;

    if (!ctx)
        return NULL;

    CMsRdpExInstance* instance = NULL;
    MsRdpEx_ArrayListIt* it = MsRdpEx_ArrayList_It(
        ctx->instances, MSRDPEX_ITERATOR_FLAG_EXCLUSIVE);

    while (!MsRdpEx_ArrayListIt_Done(it))
    {
        CMsRdpExInstance* candidate =
            (CMsRdpExInstance*)MsRdpEx_ArrayListIt_Next(it);

        if (candidate->m_hInputCaptureWnd == hWnd)
        {
            instance = candidate;
            instance->AddRef();
            break;
        }
    }

    MsRdpEx_ArrayListIt_Finish(it);
    return instance;
}

CMsRdpExInstance* MsRdpEx_InstanceManager_AttachInputWindow(HWND hInputWnd, void* pUserData)
{
    if (!MsRdpEx_UsePrivateAxLayout())
        return NULL;

    MsRdpEx_InstanceManager* ctx = g_InstanceManager;

    if (!ctx)
        return NULL;

    size_t maxPtrCount = 200;
    ITSPropertySet* pTSCoreProps = NULL;

    for (int i = 0; i < maxPtrCount; i++) {
        ITSObjectBase** ppTSObject = (ITSObjectBase**)&((size_t*)pUserData)[i];
        if (MsRdpEx_CanReadUnsafePtr(ppTSObject, 8)) {
            ITSObjectBase* pTSObject = *ppTSObject;
            if (MsRdpEx_CanReadUnsafePtr(pTSObject, sizeof(ITSObjectBase))) {
                if (pTSObject->marker == TSOBJECT_MARKER) {
                    MsRdpEx_LogPrint(DEBUG, "CIHWnd(%d): 0x%08X name: %s refCount: %d",
                        i, (size_t)pTSObject, pTSObject->name, pTSObject->refCount);

                    if (MsRdpEx_StringEqualsUnsafePtr(pTSObject->name, "CTSPropertySet")) {
                        ITSPropertySet* pTSProps = (ITSPropertySet*)pTSObject;

                        if (!pTSCoreProps && TsPropertyMap_IsCoreProps(pTSProps)) {
                            pTSCoreProps = pTSProps;
                            break;
                        }
                    }
                }
            }
        }
    }

    void* pCorePropsRaw1 = (void*)pTSCoreProps;
    void* pCorePropsRaw2 = NULL;

    if (!pCorePropsRaw1)
        return NULL;

    bool found = false;
    CMsRdpExInstance* obj = NULL;
    MsRdpEx_ArrayListIt* it = NULL;

    it = MsRdpEx_ArrayList_It(ctx->instances, MSRDPEX_ITERATOR_FLAG_EXCLUSIVE);

    while (!MsRdpEx_ArrayListIt_Done(it))
    {
        obj = (CMsRdpExInstance*)MsRdpEx_ArrayListIt_Next(it);

        obj->GetCorePropsRawPtr(&pCorePropsRaw2);

        if (pCorePropsRaw1 == pCorePropsRaw2)
        {
            found = true;
            break;
        }
    }

    MsRdpEx_ArrayListIt_Finish(it);

    if (found) {
        obj->AttachInputWindow(hInputWnd, pUserData);
    }

    return found ? obj : NULL;
}

CMsRdpExInstance* MsRdpEx_InstanceManager_FindByTscShellContainerWnd(HWND hWnd)
{
    MsRdpEx_InstanceManager* ctx = g_InstanceManager;

    if (!ctx)
        return NULL;

    bool found = false;
    CMsRdpExInstance* obj = NULL;
    MsRdpEx_ArrayListIt* it = NULL;

    it = MsRdpEx_ArrayList_It(ctx->instances, MSRDPEX_ITERATOR_FLAG_EXCLUSIVE);

    while (!MsRdpEx_ArrayListIt_Done(it))
    {
        obj = (CMsRdpExInstance*)MsRdpEx_ArrayListIt_Next(it);

        found = (obj->m_hTscShellContainerWnd == hWnd) ? true : false;

        if (found)
            break;
    }

    MsRdpEx_ArrayListIt_Finish(it);

    return found ? obj : NULL;
}

CMsRdpExInstance* MsRdpEx_InstanceManager_FindBySessionId(GUID* sessionId)
{
    MsRdpEx_InstanceManager* ctx = g_InstanceManager;

    if (!ctx)
        return NULL;

    bool found = false;
    CMsRdpExInstance* obj = NULL;
    MsRdpEx_ArrayListIt* it = NULL;

    it = MsRdpEx_ArrayList_It(ctx->instances, MSRDPEX_ITERATOR_FLAG_EXCLUSIVE);

    while (!MsRdpEx_ArrayListIt_Done(it))
    {
        obj = (CMsRdpExInstance*)MsRdpEx_ArrayListIt_Next(it);

        found = MsRdpEx_GuidIsEqual(&obj->m_sessionId, sessionId);

        if (found)
            break;
    }

    MsRdpEx_ArrayListIt_Finish(it);

    return found ? obj : NULL;
}

IMsRdpExInstance* MsRdpEx_InstanceManager_AcquireBySessionId(const GUID* sessionId)
{
    AcquireSRWLockShared(&g_InstanceManagerLock);
    MsRdpEx_InstanceManager* ctx = g_InstanceManager;
    if (!ctx) {
        ReleaseSRWLockShared(&g_InstanceManagerLock);
        return NULL;
    }

    IMsRdpExInstance* instance = NULL;
    MsRdpEx_ArrayListIt* it = MsRdpEx_ArrayList_It(ctx->instances, MSRDPEX_ITERATOR_FLAG_EXCLUSIVE);
    while (!MsRdpEx_ArrayListIt_Done(it))
    {
        CMsRdpExInstance* candidate = (CMsRdpExInstance*)MsRdpEx_ArrayListIt_Next(it);
        if (MsRdpEx_GuidIsEqual(&candidate->m_sessionId, sessionId))
        {
            candidate->AddRef();
            instance = candidate;
            break;
        }
    }

    MsRdpEx_ArrayListIt_Finish(it);
    ReleaseSRWLockShared(&g_InstanceManagerLock);
    return instance;
}

HRESULT MsRdpEx_InstanceManager_AcquireWTSPluginBySessionId(
    const GUID* sessionId, MsRdpEx_WTSPluginReference** plugin)
{
    if (!plugin)
        return E_POINTER;
    *plugin = NULL;
    if (!sessionId)
        return E_INVALIDARG;

    AcquireSRWLockShared(&g_InstanceManagerLock);
    MsRdpEx_InstanceManager* ctx = g_InstanceManager;
    if (!ctx) {
        ReleaseSRWLockShared(&g_InstanceManagerLock);
        return REGDB_E_CLASSNOTREG;
    }

    bool found = false;
    MsRdpEx_ArrayListIt* it = MsRdpEx_ArrayList_It(ctx->instances, MSRDPEX_ITERATOR_FLAG_EXCLUSIVE);

    while (!MsRdpEx_ArrayListIt_Done(it))
    {
        CMsRdpExInstance* instance = (CMsRdpExInstance*)MsRdpEx_ArrayListIt_Next(it);
        if (MsRdpEx_GuidIsEqual(&instance->m_sessionId, sessionId))
        {
            *plugin = instance->AcquireWTSPluginObject();
            found = true;
            break;
        }
    }

    MsRdpEx_ArrayListIt_Finish(it);
    ReleaseSRWLockShared(&g_InstanceManagerLock);
    return found ? S_OK : REGDB_E_CLASSNOTREG;
}

CMsRdpExtendedSettings* MsRdpEx_FindExtendedSettingsBySessionId(GUID* sessionId)
{
    CMsRdpExInstance* instance = NULL;
    CMsRdpExtendedSettings* settings = NULL;
    
    instance = MsRdpEx_InstanceManager_FindBySessionId(sessionId);

    if (!instance)
        return NULL;

    settings = instance->m_pMsRdpExtendedSettings;

    return settings;
}

// Resolve the extended settings that owns a given core property set, so the SetSecureStringProperty hook can route a
// captured PIN to the right session instance (the hook only has the raw ITSPropertySet, not a session id).
CMsRdpExtendedSettings* MsRdpEx_FindExtendedSettingsByCoreProps(void* pCoreProps)
{
    MsRdpEx_InstanceManager* ctx = g_InstanceManager;

    if (!ctx || !pCoreProps)
        return NULL;

    CMsRdpExtendedSettings* found = NULL;
    MsRdpEx_ArrayListIt* it = NULL;

    it = MsRdpEx_ArrayList_It(ctx->instances, MSRDPEX_ITERATOR_FLAG_EXCLUSIVE);

    while (!MsRdpEx_ArrayListIt_Done(it))
    {
        CMsRdpExInstance* obj = (CMsRdpExInstance*) MsRdpEx_ArrayListIt_Next(it);
        void* corePropsRaw = NULL;

        if (obj)
            obj->GetCorePropsRawPtr(&corePropsRaw);

        if (corePropsRaw == pCoreProps)
        {
            found = obj->m_pMsRdpExtendedSettings;
            break;
        }
    }

    MsRdpEx_ArrayListIt_Finish(it);

    return found;
}

MsRdpEx_InstanceManager* MsRdpEx_InstanceManager_New()
{
    MsRdpEx_InstanceManager* ctx;

    ctx = (MsRdpEx_InstanceManager*)calloc(1, sizeof(MsRdpEx_InstanceManager));

    if (!ctx)
        return NULL;

    ctx->instances = MsRdpEx_ArrayList_New(true);

    if (!ctx->instances)
        goto error;

    MsRdpEx_ArrayList_Object(ctx->instances)->fnObjectFree =
        (MSRDPEX_OBJECT_FREE_FN) MsRdpEx_RdpInstance_Free;

    return ctx;
error:
    MsRdpEx_InstanceManager_Free(ctx);
    return NULL;
}

void MsRdpEx_InstanceManager_Free(MsRdpEx_InstanceManager* ctx)
{
    if (!ctx)
        return;

    if (ctx->instances) {
        MsRdpEx_ArrayList_Free(ctx->instances);
        ctx->instances = NULL;
    }
}

MsRdpEx_InstanceManager* MsRdpEx_InstanceManager_Get()
{
    AcquireSRWLockExclusive(&g_InstanceManagerLock);
    if (!g_InstanceManager)
        g_InstanceManager = MsRdpEx_InstanceManager_New();

    g_RefCount++;

    MsRdpEx_InstanceManager* ctx = g_InstanceManager;
    ReleaseSRWLockExclusive(&g_InstanceManagerLock);
    return ctx;
}

void MsRdpEx_InstanceManager_Release()
{
    AcquireSRWLockExclusive(&g_InstanceManagerLock);
    g_RefCount--;

    if (g_RefCount < 0)
        g_RefCount = 0;

    MsRdpEx_InstanceManager* ctx = NULL;
    if (g_InstanceManager && (g_RefCount < 1))
    {
        ctx = g_InstanceManager;
        g_InstanceManager = NULL;
    }
    ReleaseSRWLockExclusive(&g_InstanceManagerLock);
    MsRdpEx_InstanceManager_Free(ctx);
}
