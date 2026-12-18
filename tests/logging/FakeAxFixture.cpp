#include <windows.h>
#include <unknwn.h>

#include <stdint.h>

// Stand-in RDP ActiveX DLL. Built as ironrdpax.dll (IronRDP backend) and
// fakemstscax.dll (Microsoft backend) to observe how MsRdpEx forwards activation.

static LONG g_getClassObjectCalls = 0;

class FakeClassFactory : public IClassFactory
{
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
    {
        if (!object)
            return E_POINTER;

        *object = NULL;

        if (iid != IID_IUnknown && iid != IID_IClassFactory)
            return E_NOINTERFACE;

        *object = static_cast<IClassFactory*>(this);
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override { return (ULONG)InterlockedDecrement(&refs); }

    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown*, REFIID, void** object) override
    {
        if (object)
            *object = NULL;

        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE LockServer(BOOL) override { return S_OK; }

    LONG refs = 1;
};

static FakeClassFactory g_factory;

extern "C" HRESULT STDAPICALLTYPE DllGetClassObject(REFCLSID, REFIID riid, LPVOID* ppv)
{
    InterlockedIncrement(&g_getClassObjectCalls);
    return g_factory.QueryInterface(riid, ppv);
}

extern "C" HRESULT STDAPICALLTYPE DllCanUnloadNow()
{
    return S_FALSE;
}

extern "C" uint64_t STDAPICALLTYPE DllGetTscCtlVer()
{
    return 0x1000;
}

extern "C" IClassFactory* STDAPICALLTYPE FakeAx_GetClassFactory()
{
    return &g_factory;
}

extern "C" LONG STDAPICALLTYPE FakeAx_GetClassObjectCalls()
{
    return g_getClassObjectCalls;
}

extern "C" LONG STDAPICALLTYPE FakeAx_GetFactoryRefs()
{
    return g_factory.refs;
}
