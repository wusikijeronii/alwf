#pragma once

#include <acul/enum.hpp>
#include <acul/functional/function.hpp>
#include <acul/hash/hashmap.hpp>
#include <acul/string/utils.hpp>
#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

namespace alwf
{
    enum class http_method
    {
        get,
        post,
        put,
        del
    };

    struct http_request
    {
        http_method method;
        acul::string path;
        acul::string query;
        acul::string body;
        void *request_ctx;

        acul::string get_header(const ACUL_NATIVE_CHAR *header) const;
    };

    class http_response
    {
    public:
        const char *content_type;

        virtual ~http_response() = default;

        http_response(const char *content_type) : content_type(content_type) {}

        virtual const char *data() const = 0;
        virtual size_t size() const = 0;
    };

    class http_text_response final : public http_response
    {
    public:
        acul::string content;

        http_text_response(const acul::string &content, const char *content_type = "text/html")
            : http_response(content_type), content(content)
        {
        }

        virtual const char *data() const override { return content.c_str(); }

        virtual size_t size() const override { return content.size(); }
    };

    class http_binary_response final : public http_response
    {
    public:
        acul::vector<char> content;

        http_binary_response(const acul::vector<char> &content, const char *content_type = "application/octet-stream")
            : http_response(content_type), content(content)
        {
        }

        http_binary_response(acul::vector<char> &&content, const char *content_type = "application/octet-stream")
            : http_response(content_type), content(acul::move(content))
        {
        }

        http_binary_response(const char *content_type = "application/octet-stream") : http_response(content_type) {}

        virtual const char *data() const override { return content.data(); }
        virtual size_t size() const override { return content.size(); }
    };

    class http_binary_view_response final : public http_response
    {
    public:
        const char *buf;
        size_t len;

        virtual const char *data() const override { return buf; }
        virtual size_t size() const override { return len; }

        http_binary_view_response(const char *buf, size_t len, const char *content_type = "application/octet-stream")
            : http_response(content_type), buf(buf), len(len)
        {
        }

        http_binary_view_response(const char *content_type = "application/octet-stream")
            : http_response(content_type), buf(nullptr), len(0)
        {
        }
    };

    class http_json_response final : public http_response
    {
    public:
        acul::string json;

        http_json_response(rapidjson::Document &&d, const char *content_type = "application/json")
            : http_response(content_type)
        {
            rapidjson::StringBuffer buf;
            rapidjson::Writer<rapidjson::StringBuffer> w(buf);
            d.Accept(w);
            json.assign(buf.GetString(), buf.GetSize());
        }

        http_json_response(const acul::string &json, const char *content_type = "application/json")
            : http_response(content_type), json(json)
        {
        }

        const char *data() const override { return json.c_str(); }
        size_t size() const override { return json.size(); }
    };

    using event_handler = acul::function<void(const rapidjson::Value &)>;
    using route_handler = acul::function<http_response *(const http_request &)>;

    struct router
    {
        using route_store = acul::hashmap<acul::string, route_handler>;

        route_store get;
        route_store post;
        route_store put;
        route_store del;
    };

    using handler_router = acul::hashmap<acul::string, event_handler>;

    struct window_flags_scope
    {
        enum enum_type : uint32_t
        {
            decorated = 1u << 0,
            resizable = 1u << 1,
            minimize_box = 1u << 2
        };
    };
    ACUL_ENUM_FLAGS(window_flags);

    struct options
    {
        // Window
        const char *title = "Alwf App";
        int width = 800;
        int height = 600;
        bool center_on_open = false;
        window_flags flags = window_flags::decorated | window_flags::resizable | window_flags::minimize_box;

        // i18n
        const char **languages = nullptr;
        size_t language_count = 0;
        const char *gettext_domain = "app";
        const char *locales_dir = "locales";

        // Log
        const char *log_file = nullptr;

        // Static files
        const char *static_assets = nullptr;

        // Navigation
        alwf::router *router = nullptr;
        alwf::handler_router *handler_router = nullptr;
        const char *start_path = "/";

        // WebView2 user data folder (UTF-8). Null uses ./cache.
        const char *webview_data_dir = nullptr;
    };

    // A completed init/run/shutdown cycle may be followed by another init.
    void init(const options &opt);
    void run();
    void close_window();
    void minimize_window();
    // Present a window opened in response to a user action.
    void activate_window();
    // Start a native move from a primary pointer press on the custom titlebar.
    void begin_window_drag();
    // Update the initialized window on the UI thread. Size is the client area in pixels.
    void set_window_size(int width, int height);
    void set_window_title(const acul::string &title);
    void shutdown();
    void send_json_to_frontend(const rapidjson::Value &json);
} // namespace alwf
