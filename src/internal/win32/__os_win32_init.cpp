#include <acul/assert.hpp>
#include <acul/log.hpp>
#include <acul/string/utils.hpp>
#include <awin/native_access.hpp>
#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
#include <shlwapi.h>
#include "../framework.hpp"
#include "init.hpp"
#include "platform.hpp"

namespace alwf
{

    win32_platform_data platform;

    // ----------------------------------------------------
    // WebMessageHandler
    // ----------------------------------------------------
    HRESULT STDMETHODCALLTYPE web_message_handler::Invoke(ICoreWebView2 *sender,
                                                          ICoreWebView2WebMessageReceivedEventArgs *args)
    {
        ACUL_ASSERT(ctx && ctx->handler_router);
        LPWSTR message = nullptr;
        args->get_WebMessageAsJson(&message);
        if (message)
        {
            auto u8message = acul::utf16_to_utf8(acul::u16string(reinterpret_cast<const char16_t *>(message)));
            rapidjson::Document doc;
            doc.Parse(u8message.c_str());
            if (!doc.HasParseError() && doc.HasMember("handler"))
            {
                acul::string handler = doc["handler"].GetString();
                auto it = ctx->handler_router->find(handler);
                if (it != ctx->handler_router->end()) it->second(doc);
                else LOG_ERROR("No such handler: %s", handler.c_str());
            }
        }
        CoTaskMemFree(message);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE web_message_handler::QueryInterface(REFIID riid, void **ppvObject)
    {
        if (!memcmp(&riid, &IID_IUnknown, sizeof(GUID)) ||
            !memcmp(&riid, &IID_ICoreWebView2WebMessageReceivedEventHandler, sizeof(GUID)))
        {
            *ppvObject = static_cast<ICoreWebView2WebMessageReceivedEventHandler *>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    acul::string url_to_path(LPCWSTR url)
    {
        const auto value = acul::utf16_to_utf8(acul::u16string(reinterpret_cast<const char16_t *>(url)));
        return value.compare(0, 16, "file://localhost") == 0 ? value.substr(16) : value;
    }

    void create_web_response(http_response *res, Microsoft::WRL::ComPtr<ICoreWebView2WebResourceResponse> &res_raw)
    {
        Microsoft::WRL::ComPtr<IStream> stream;
        size_t size = res->size();
        HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, size);
        void *pMem = GlobalLock(hMem);
        memcpy(pMem, res->data(), size);
        GlobalUnlock(hMem);
        CreateStreamOnHGlobal(hMem, TRUE, &stream);
        acul::string headers = acul::format("Content-Type: %s\r\nContent-Length: %d", res->content_type, size);
        acul::u16string w_headers = acul::utf8_to_utf16(headers);
        platform.web_view_environment->CreateWebResourceResponse(stream.Get(), 200, L"OK", (LPWSTR)w_headers.c_str(),
                                                                 &res_raw);
    }

    static inline http_method parse_method(LPWSTR str)
    {
        static const acul::hashmap<acul::string, http_method> methods = {{"GET", http_method::get},
                                                                         {"POST", http_method::post},
                                                                         {"PUT", http_method::put},
                                                                         {"DELETE", http_method::del}};
        const auto method = acul::utf16_to_utf8(acul::u16string(reinterpret_cast<const char16_t *>(str)));
        auto it = methods.find(method);
        if (it != methods.end()) return it->second;
        LOG_ERROR("Unsupported method: %s", method.c_str());
        return http_method::get;
    }

    static acul::string read_stream(IStream *s)
    {
        if (!s) return {};
        constexpr ULONG CHUNK = 1 << 14;
        acul::string out;
        char buf[CHUNK];
        for (;;)
        {
            ULONG read = 0;
            HRESULT hr = s->Read(buf, CHUNK, &read);
            if (FAILED(hr) || read == 0) break;
            out.append(buf, buf + read);
        }
        LARGE_INTEGER li{{0}};
        s->Seek(li, STREAM_SEEK_SET, nullptr);
        return out;
    }

    static bool wants_json_from(const http_request &req)
    {
        auto accept = req.get_header(ACUL_C_STR("Accept"));
        if (!accept.empty() && acul::find_insensitive_case(accept, "application/json") != acul::string::npos)
            return true;
        auto xrw = req.get_header(ACUL_C_STR("X-Requested-With"));
        if (!xrw.empty() && (stricmp(xrw.data(), "fetch") || stricmp(xrw.data(), "XMLHttpRequest"))) return true;
        return false;
    }

    http_response *emit_error(const http_request &req, const char *err)
    {
        LOG_ERROR("%s", err);
        if (wants_json_from(req))
        {
            rapidjson::Document d;
            d.SetObject();
            auto &a = d.GetAllocator();
            d.AddMember("success", false, a);
            rapidjson::Value e(err, a);
            d.AddMember("error", e, a);
            return acul::alloc<http_json_response>(acul::move(d));
        }
        else return acul::alloc<http_text_response>(err, "text/plain");
    }

    // ----------------------------------------------------
    // WebResourceRequestedHandler
    // ----------------------------------------------------
    HRESULT STDMETHODCALLTYPE web_resource_requested_handler::Invoke(ICoreWebView2 *sender,
                                                                     ICoreWebView2WebResourceRequestedEventArgs *args)
    {
        ACUL_ASSERT(ctx && ctx->router);
        Microsoft::WRL::ComPtr<ICoreWebView2WebResourceRequest> request_raw;
        args->get_Request(&request_raw);

        LPWSTR uri;
        if (auto r = request_raw->get_Uri(&uri) != S_OK) return r;

        Microsoft::WRL::ComPtr<ICoreWebView2WebResourceResponse> response;
        http_request req;

        LPWSTR method_str;
        if (auto r = request_raw->get_Method(&method_str) != S_OK) return r;
        req.method = parse_method(method_str);

        acul::string path = url_to_path(uri);
        parse_request_url(path, req);

        Microsoft::WRL::ComPtr<IStream> content;
        request_raw->get_Content(&content);
        if (content) req.body = read_stream(content.Get());

        Microsoft::WRL::ComPtr<ICoreWebView2HttpRequestHeaders> headers;
        request_raw->get_Headers(&headers);
        req.request_ctx = (void *)headers.Get();

        router::route_store *router = nullptr;
        switch (req.method)
        {
            case http_method::get:
                router = &ctx->router->get;
                break;
            case http_method::post:
                router = &ctx->router->post;
                break;
            case http_method::put:
                router = &ctx->router->put;
                break;
            case http_method::del:
                router = &ctx->router->del;
                break;
            default:
                return S_OK;
        }

        auto it = router->find(path);
        if (it != router->end())
        {
            http_response *res = nullptr;
            try
            {
                res = it->second(req);
                if (!res) res = emit_error(req, "Route handler returned null response");
            }
            catch (const acul::std_exception &e)
            {
                res = emit_error(req, e.what());
            }
            create_web_response(res, response);
            acul::release(res);
        }
        else
        {
            if (auto *res = load_static_file(path)) create_web_response(res, response);
            else
                platform.web_view_environment->CreateWebResourceResponse(nullptr, 404, L"Not Found",
                                                                         L"Content-Type: text/html", &response);
        }

        args->put_Response(response.Get());
        return S_OK;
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
        EventRegistrationToken tokens[2];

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
        if (!memcmp(&riid, &IID_IUnknown, sizeof(GUID)) ||
            !memcmp(&riid, &IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, sizeof(GUID)))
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
        if (!memcmp(&riid, &IID_IUnknown, sizeof(GUID)) ||
            !memcmp(&riid, &IID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, sizeof(GUID)))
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
        const auto result = CreateCoreWebView2EnvironmentWithOptions(nullptr, reinterpret_cast<LPCWSTR>(cache.c_str()), nullptr, handler.Get());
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

    void send_json_to_frontend(const rapidjson::Value &json)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        json.Accept(writer);
        acul::u16string wJson = acul::utf8_to_utf16(buffer.GetString());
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
