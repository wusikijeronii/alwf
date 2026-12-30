#include <acul/cstring.hpp>
#include <acul/log.hpp>
#include <acul/string/utils.hpp>
#include <awin/native_access.hpp>
#include <shellapi.h>
#include <shlwapi.h>
#include "../framework.hpp"
#include "init.hpp"
#include "platform.hpp"

namespace alwf
{

    win32_platform_data platform;

    struct task_string
    {
        task_string() = default;
        task_string(const task_string &) = delete;
        task_string &operator=(const task_string &) = delete;
        LPWSTR ptr = nullptr;
        ~task_string() { CoTaskMemFree(ptr); }
        acul::string utf8() const
        { return ptr ? acul::utf16_to_utf8(acul::u16string(reinterpret_cast<const char16_t *>(ptr))) : acul::string{}; }
        bool local() const { return ptr && !wcsncmp(ptr, L"file://localhost/", 17); }
    };

    static void external_link(const task_string &uri, BOOL gesture)
    {
        if (gesture && ctx && uri.ptr && (!wcsncmp(uri.ptr, L"https://", 8) || !wcsncmp(uri.ptr, L"http://", 7)))
            ShellExecuteW(nullptr, L"open", uri.ptr, nullptr, nullptr, SW_SHOWNORMAL);
    }

    template <class Interface, class Args, const IID *Id>
    class navigation_handler final : public Interface
    {
        LONG refs = 1;

    public:
        ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
        ULONG STDMETHODCALLTYPE Release() override
        {
            auto n = InterlockedDecrement(&refs);
            if (!n) acul::release(this);
            return n;
        }
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override
        {
            if (!out) return E_POINTER;
            *out = nullptr;
            if (id != IID_IUnknown && id != *Id) return E_NOINTERFACE;
            *out = static_cast<Interface *>(this);
            AddRef();
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2 *view, Args *args) override
        {
            task_string uri;
            args->get_Uri(&uri.ptr);
            BOOL gesture = FALSE;
            args->get_IsUserInitiated(&gesture);
            if constexpr (requires { args->put_Handled(TRUE); })
            {
                args->put_Handled(TRUE);
                if (uri.local()) return view->Navigate(uri.ptr);
            }
            else if (!uri.local()) args->put_Cancel(TRUE);
            external_link(uri, gesture);
            return S_OK;
        }
    };

    HRESULT STDMETHODCALLTYPE web_message_handler::Invoke(ICoreWebView2 *sender,
                                                          ICoreWebView2WebMessageReceivedEventArgs *args)
    {
        task_string source, message;
        if (!ctx || sender != platform.web_view.Get() || FAILED(args->get_Source(&source.ptr)) || !source.local())
            return S_OK;
        if (SUCCEEDED(args->get_WebMessageAsJson(&message.ptr)) && message.ptr)
            dispatch_message(message.utf8().c_str());
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE web_message_handler::QueryInterface(REFIID riid, void **ppvObject)
    {
        if (!acul::memcmp(&riid, &IID_IUnknown, sizeof(GUID)) ||
            !acul::memcmp(&riid, &IID_ICoreWebView2WebMessageReceivedEventHandler, sizeof(GUID)))
        {
            *ppvObject = static_cast<ICoreWebView2WebMessageReceivedEventHandler *>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    static HRESULT create_web_response(const http_response &res, ICoreWebView2WebResourceRequestedEventArgs *args)
    {
        using Microsoft::WRL::ComPtr;
        ComPtr<IStream> stream;
        acul::string headers;
        if (res.status != http_status::no_content)
        {
            const auto size = res.size();
            if (size)
            {
                HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, size);
                if (!mem) return E_OUTOFMEMORY;
                void *p = GlobalLock(mem);
                if (!p)
                {
                    GlobalFree(mem);
                    return E_OUTOFMEMORY;
                }
                acul::memcpy(p, res.data(), size);
                GlobalUnlock(mem);
                auto hr = CreateStreamOnHGlobal(mem, TRUE, &stream);
                if (FAILED(hr))
                {
                    GlobalFree(mem);
                    return hr;
                }
                ULARGE_INTEGER length{};
                length.QuadPart = size;
                if (FAILED(hr = stream->SetSize(length))) return hr;
            }
            headers = "Content-Type: ";
            headers += res.content_type ? res.content_type : "application/octet-stream";
            headers += "\r\nContent-Length: ";
            headers += acul::to_string(size);
            headers += "\r\n";
        }
        for (const auto &h : res.headers.entries())
        {
            headers += h.name;
            headers += ": ";
            headers += h.value;
            headers += "\r\n";
        }
        auto wide = acul::utf8_to_utf16(headers);
        auto reason = acul::utf8_to_utf16(reason_phrase(res.status));
        ComPtr<ICoreWebView2WebResourceResponse> response;
        auto hr = platform.web_view_environment->CreateWebResourceResponse(
            stream.Get(), static_cast<int>(res.status), reinterpret_cast<LPCWSTR>(reason.c_str()),
            reinterpret_cast<LPCWSTR>(wide.c_str()), &response);
        if (FAILED(hr)) return hr;
        return args->put_Response(response.Get());
    }

    static HRESULT read_stream(IStream *s, acul::string &out)
    {
        constexpr ULONG CHUNK = 1 << 14;
        char buf[CHUNK];
        for (;;)
        {
            ULONG read = 0;
            HRESULT hr = s->Read(buf, CHUNK, &read);
            if (FAILED(hr)) return hr;
            if (!read) break;
            out.append(buf, buf + read);
        }
        LARGE_INTEGER li{{0}};
        s->Seek(li, STREAM_SEEK_SET, nullptr);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE web_resource_requested_handler::Invoke(ICoreWebView2 *sender,
                                                                     ICoreWebView2WebResourceRequestedEventArgs *args)
    {
        using Microsoft::WRL::ComPtr;
        if (!ctx || sender != platform.web_view.Get()) return E_ABORT;
        ComPtr<ICoreWebView2WebResourceRequest> raw;
        task_string uri, method;
        if (FAILED(args->get_Request(&raw)) || !raw || FAILED(raw->get_Uri(&uri.ptr)) || !uri.local() ||
            FAILED(raw->get_Method(&method.ptr)))
            return E_FAIL;
        http_request req;
        req.method = parse_method(method.utf8().c_str());
        parse_request_url(uri.utf8().substr(16), req);
        ComPtr<IStream> content;
        if (FAILED(raw->get_Content(&content))) return E_FAIL;
        if (content && FAILED(read_stream(content.Get(), req.body))) return E_FAIL;
        ComPtr<ICoreWebView2HttpRequestHeaders> headers;
        raw->get_Headers(&headers);
        req.request_ctx = headers.Get();
        auto result = dispatch_request(req);
        return create_web_response(*result.response, args);
    }

    static acul::string get_header_case_insensitive(ICoreWebView2HttpRequestHeaders *headers, const wchar_t *header)
    {
        using Microsoft::WRL::ComPtr;
        ComPtr<ICoreWebView2HttpHeadersCollectionIterator> it;
        if (SUCCEEDED(headers->GetIterator(&it)) && it)
        {
            BOOL has = FALSE;
            while (SUCCEEDED(it->get_HasCurrentHeader(&has)) && has)
            {
                LPWSTR k = nullptr, v = nullptr;
                if (SUCCEEDED(it->GetCurrentHeader(&k, &v)))
                {
                    if (k && StrCmpIW(k, header) == 0)
                    {
                        acul::string out;
                        if (v) out = acul::utf16_to_utf8(acul::u16string(reinterpret_cast<const char16_t *>(v)));
                        if (k) CoTaskMemFree(k);
                        if (v) CoTaskMemFree(v);
                        return out;
                    }
                }
                if (k) CoTaskMemFree(k);
                if (v) CoTaskMemFree(v);
                BOOL moved = FALSE;
                it->MoveNext(&moved);
            }
        }
        return {};
    }

    acul::string http_request::get_header(const ACUL_NATIVE_CHAR *header) const
    {
        using Microsoft::WRL::ComPtr;
        if (!request_ctx || !header) return {};

        auto *headers = static_cast<ICoreWebView2HttpRequestHeaders *>(request_ctx);
        if (LPWSTR val = nullptr; SUCCEEDED(headers->GetHeader((LPWSTR)header, &val)) && val)
        {
            acul::string out = acul::utf16_to_utf8(acul::u16string(reinterpret_cast<const char16_t *>(val)));
            CoTaskMemFree(val);
            return out;
        }
        return get_header_case_insensitive(headers, (LPWSTR)header);
    }

    // ----------------------------------------------------
    // WebView2ControllerHandler
    // ----------------------------------------------------
    HRESULT STDMETHODCALLTYPE webview_controller_handler::Invoke(HRESULT result, ICoreWebView2Controller *controller)
    {
        if (!controller) return E_FAIL;
        if (_generation != platform.generation || !ctx || !IsWindow(_hwnd))
        {
            controller->Close();
            return S_OK;
        }

        platform.web_view_controller = controller;
        Microsoft::WRL::ComPtr<ICoreWebView2> webView;
        controller->get_CoreWebView2(&webView);
        Microsoft::WRL::ComPtr<ICoreWebView2Settings> settings;
        webView->get_Settings(&settings);
        settings->put_IsWebMessageEnabled(TRUE);
        platform.web_view = webView.Get();
        EventRegistrationToken tokens[5]{};
        using Nav =
            navigation_handler<ICoreWebView2NavigationStartingEventHandler, ICoreWebView2NavigationStartingEventArgs,
                               &IID_ICoreWebView2NavigationStartingEventHandler>;
        using Popup =
            navigation_handler<ICoreWebView2NewWindowRequestedEventHandler, ICoreWebView2NewWindowRequestedEventArgs,
                               &IID_ICoreWebView2NewWindowRequestedEventHandler>;
        Microsoft::WRL::ComPtr<Nav> nav;
        nav.Attach(acul::alloc<Nav>());
        Microsoft::WRL::ComPtr<Popup> popup;
        popup.Attach(acul::alloc<Popup>());
        if (FAILED(webView->add_NavigationStarting(nav.Get(), &tokens[2])) ||
            FAILED(webView->add_FrameNavigationStarting(nav.Get(), &tokens[3])) ||
            FAILED(webView->add_NewWindowRequested(popup.Get(), &tokens[4])))
            return E_FAIL;

        Microsoft::WRL::ComPtr<web_resource_requested_handler> handler;
        handler.Attach(acul::alloc<web_resource_requested_handler>());
        webView->AddWebResourceRequestedFilter(L"file://localhost/*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
        webView->add_WebResourceRequested(handler.Get(), &tokens[0]);

        Microsoft::WRL::ComPtr<web_message_handler> messageHandler;
        messageHandler.Attach(acul::alloc<web_message_handler>());
        webView->add_WebMessageReceived(messageHandler.Get(), &tokens[1]);

        auto uri = acul::utf8_to_utf16(acul::string("file://localhost") + ctx->start_path);
        webView->Navigate(reinterpret_cast<LPCWSTR>(uri.c_str()));

        RECT bounds;
        GetClientRect(_hwnd, &bounds);
        controller->put_Bounds(bounds);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE webview_controller_handler::QueryInterface(REFIID riid, void **ppvObject)
    {
        if (!acul::memcmp(&riid, &IID_IUnknown, sizeof(GUID)) ||
            !acul::memcmp(&riid, &IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, sizeof(GUID)))
        {
            *ppvObject = static_cast<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler *>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    // ----------------------------------------------------
    // WebView2EnvHandler
    // ----------------------------------------------------
    HRESULT STDMETHODCALLTYPE webview_environment_handler::Invoke(HRESULT result, ICoreWebView2Environment *env)
    {
        if (_generation != platform.generation || !ctx || !IsWindow(_hwnd)) return S_OK;
        if (env)
        {
            Microsoft::WRL::ComPtr<webview_controller_handler> handler;
            handler.Attach(acul::alloc<webview_controller_handler>(_hwnd, _generation));
            env->CreateCoreWebView2Controller(_hwnd, handler.Get());
            platform.web_view_environment = env;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE webview_environment_handler::QueryInterface(REFIID riid, void **ppvObject)
    {
        if (!acul::memcmp(&riid, &IID_IUnknown, sizeof(GUID)) ||
            !acul::memcmp(&riid, &IID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, sizeof(GUID)))
        {
            *ppvObject = static_cast<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    void init_web_view(awin::window *window, const char *data_dir)
    {
        HWND hwnd = awin::native_access::get_hwnd(*window);
        const auto cache = acul::utf8_to_utf16(data_dir ? data_dir : "./cache");
        Microsoft::WRL::ComPtr<webview_environment_handler> handler;
        handler.Attach(acul::alloc<webview_environment_handler>(hwnd, ++platform.generation));
        const auto result = CreateCoreWebView2EnvironmentWithOptions(nullptr, reinterpret_cast<LPCWSTR>(cache.c_str()),
                                                                     nullptr, handler.Get());
        if (FAILED(result)) throw acul::runtime_error("Failed to initialize WebView2.");
    }

    void destroy_platform()
    {
        ++platform.generation;
        if (platform.web_view_controller) platform.web_view_controller->Close();
        platform.web_view.Reset();
        platform.web_view_controller.Reset();
        platform.web_view_environment.Reset();
    }

    void deliver_message(const acul::string &json)
    {
        task_string source;
        if (!platform.web_view || FAILED(platform.web_view->get_Source(&source.ptr)) || !source.local()) return;
        auto wJson = acul::utf8_to_utf16(json);
        platform.web_view->PostWebMessageAsJson((LPCWSTR)wJson.c_str());
    }

    void on_resize(awin::window *window, acul::point<i32> size)
    {
        if (!platform.web_view_controller) return;

        HWND hwnd = awin::native_access::get_hwnd(*window);
        if (!hwnd) return;

        if (size.x <= 0 || size.y <= 0)
        {
            RECT rc{0, 0, 1, 1};
            platform.web_view_controller->put_Bounds(rc);
            return;
        }

        RECT bounds{0, 0, size.x, size.y};
        platform.web_view_controller->put_Bounds(bounds);
        platform.web_view_controller->NotifyParentWindowPositionChanged();
    }

    void on_move()
    {
        if (!platform.web_view_controller) return;
        platform.web_view_controller->NotifyParentWindowPositionChanged();
    }
} // namespace alwf
