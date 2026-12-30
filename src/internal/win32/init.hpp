#pragma once

#include <WebView2.h>
#include <acul/memory/alloc.hpp>
#include <acul/scalars.hpp>
#include <windows.h>
#include <wrl.h>
#include <wrl/client.h>

namespace alwf
{
    // ----------------------------------------------------
    // WebMessageHandler
    // ----------------------------------------------------
    class web_message_handler final : public ICoreWebView2WebMessageReceivedEventHandler
    {
    public:
        web_message_handler() : _refCount(1) {}

        HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2 *sender,
                                         ICoreWebView2WebMessageReceivedEventArgs *args) override;

        ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&_refCount); }
        ULONG STDMETHODCALLTYPE Release() override
        {
            ULONG ref = InterlockedDecrement(&_refCount);
            if (ref == 0) acul::release(this);
            return ref;
        }
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppvObject) override;

    private:
        LONG _refCount;
    };

    // ----------------------------------------------------
    // WebResourceRequestedHandler
    // ----------------------------------------------------
    class web_resource_requested_handler : public ICoreWebView2WebResourceRequestedEventHandler
    {
    public:
        web_resource_requested_handler() : _refCount(1) {}

        HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2 *sender,
                                         ICoreWebView2WebResourceRequestedEventArgs *args) override;

        ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&_refCount); }
        ULONG STDMETHODCALLTYPE Release() override
        {
            ULONG ref = InterlockedDecrement(&_refCount);
            if (ref == 0) acul::release(this);
            return ref;
        }

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppvObject) override
        {
            if (riid == IID_IUnknown || riid == IID_ICoreWebView2WebResourceRequestedEventHandler)
            {
                *ppvObject = static_cast<ICoreWebView2WebResourceRequestedEventHandler *>(this);
                AddRef();
                return S_OK;
            }
            *ppvObject = nullptr;
            return E_NOINTERFACE;
        }

    private:
        LONG _refCount;
    };

    // ----------------------------------------------------
    // WebView2ControllerHandler
    // ----------------------------------------------------
    class webview_controller_handler final : public ICoreWebView2CreateCoreWebView2ControllerCompletedHandler
    {
    public:
        webview_controller_handler(HWND hwnd, u64 generation) : _hwnd(hwnd), _generation(generation), _refCount(1)
        {
        }

        HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Controller *controller) override;
        ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&_refCount); }
        ULONG STDMETHODCALLTYPE Release() override
        {
            ULONG ref = InterlockedDecrement(&_refCount);
            if (ref == 0) acul::release(this);
            return ref;
        }
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppvObject) override;

    private:
        HWND _hwnd;
        u64 _generation;
        ULONG _refCount;
    };

    // ----------------------------------------------------
    // WebView2EnvHandler
    // ----------------------------------------------------
    class webview_environment_handler final : public ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler
    {
    public:
        webview_environment_handler(HWND hwnd, u64 generation) : _hwnd(hwnd), _generation(generation), _refCount(1) {}

        HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Environment *env) override;
        ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&_refCount); }
        ULONG STDMETHODCALLTYPE Release() override
        {
            ULONG ref = InterlockedDecrement(&_refCount);
            if (ref == 0) acul::release(this);
            return ref;
        }
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppvObject) override;

    private:
        HWND _hwnd;
        u64 _generation;
        ULONG _refCount;
    };
} // namespace alwf