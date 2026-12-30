#include <acul/log.hpp>
#include <acul/string/string.hpp>
#include <acul/string/utils.hpp>
#include <gtk/gtk.h>
#include "../framework.hpp"
#include "platform.hpp"

namespace alwf
{
    linux_platform_data platform;

    static void finish_with_response(WebKitURISchemeRequest *request, const http_response &res)
    {
        const bool empty = res.status == http_status::no_content;
        const size_t size = empty ? 0 : res.size();
        GBytes *bytes = g_bytes_new(size ? res.data() : nullptr, size);
        auto *stream = g_memory_input_stream_new_from_bytes(bytes);
        g_bytes_unref(bytes);
        auto *response = webkit_uri_scheme_response_new(stream, size);
        g_object_unref(stream);
        webkit_uri_scheme_response_set_status(response, static_cast<u16>(res.status), reason_phrase(res.status));
        auto *headers = soup_message_headers_new(SOUP_MESSAGE_HEADERS_RESPONSE);
        for (const auto &h : res.headers.entries())
            soup_message_headers_append(headers, h.name.c_str(), h.value.c_str());
        if (!empty)
        {
            soup_message_headers_set_content_length(headers, size);
            soup_message_headers_replace(headers, "Content-Type",
                                         res.content_type ? res.content_type : "application/octet-stream");
        }
        webkit_uri_scheme_response_set_http_headers(response, headers);
        if (!empty)
            webkit_uri_scheme_response_set_content_type(response, res.content_type ? res.content_type
                                                                                   : "application/octet-stream");
        webkit_uri_scheme_request_finish_with_response(request, response);
        g_object_unref(response);
    }

    acul::string http_request::get_header(const ACUL_NATIVE_CHAR *header) const
    {
        if (!request_ctx || !header) return {};
        auto *hdrs = static_cast<SoupMessageHeaders *>(request_ctx);
        const char *val = soup_message_headers_get_one(hdrs, (const char *)header);
        if (!val) return {};
        return acul::string(val);
    }

    static void app_scheme_request_cb(WebKitURISchemeRequest *request_raw, gpointer)
    {
        const gchar *uri = webkit_uri_scheme_request_get_uri(request_raw);
        if (!ctx || !uri || !g_str_has_prefix(uri, "app:///") ||
            webkit_uri_scheme_request_get_web_view(request_raw) != platform.web_view)
        {
            http_text_response denied("Forbidden", "text/plain");
            denied.status = http_status::forbidden;
            finish_with_response(request_raw, denied);
            return;
        }
        http_request req;
        parse_request_url(uri + 6, req);
        req.method = parse_method(webkit_uri_scheme_request_get_http_method(request_raw));
        req.request_ctx = webkit_uri_scheme_request_get_http_headers(request_raw);
        if (auto *body = webkit_uri_scheme_request_get_http_body(request_raw))
        {
            char buf[1 << 14];
            GError *err = nullptr;
            gssize n;
            while ((n = g_input_stream_read(body, buf, sizeof(buf), nullptr, &err)) > 0) req.body.append(buf, buf + n);
            g_object_unref(body);
            if (err)
            {
                webkit_uri_scheme_request_finish_error(request_raw, err);
                g_error_free(err);
                return;
            }
        }
        auto result = dispatch_request(req);
        finish_with_response(request_raw, *result.response);
    }

    static WebKitWebView *on_create_web_view(WebKitWebView *webview, WebKitNavigationAction *nav, gpointer)
    {
        WebKitURIRequest *req = webkit_navigation_action_get_request(nav);
        const gchar *uri = webkit_uri_request_get_uri(req);
        if (uri && g_str_has_prefix(uri, "app:///")) webkit_web_view_load_uri(webview, uri);

        return nullptr;
    }

    static void on_js_message(WebKitUserContentManager *mgr, WebKitJavascriptResult *result, gpointer)
    {
        if (!platform.web_view || mgr != webkit_web_view_get_user_content_manager(platform.web_view)) return;
        auto *uri = webkit_web_view_get_uri(platform.web_view);
        if (!uri || !g_str_has_prefix(uri, "app:///")) return;
        auto *value = webkit_javascript_result_get_js_value(result);
        if (!jsc_value_is_string(value)) return;
        char *json_str = jsc_value_to_string(value);
        dispatch_message(json_str);
        g_free(json_str);
    }

    static gboolean on_decide_policy(WebKitWebView *webview, WebKitPolicyDecision *decision,
                                     WebKitPolicyDecisionType type, gpointer)
    {
        if (type != WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION &&
            type != WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION)
            return FALSE;

        WebKitNavigationPolicyDecision *nav_decision = WEBKIT_NAVIGATION_POLICY_DECISION(decision);
        WebKitNavigationAction *action = webkit_navigation_policy_decision_get_navigation_action(nav_decision);
        WebKitURIRequest *req = webkit_navigation_action_get_request(action);
        const gchar *uri = webkit_uri_request_get_uri(req);
        if (!uri || !g_str_has_prefix(uri, "app:///"))
        {
            if (uri && ctx && webkit_navigation_action_is_user_gesture(action) &&
                (g_str_has_prefix(uri, "https://") || g_str_has_prefix(uri, "http://")))
                gtk_show_uri_on_window(nullptr, uri, GDK_CURRENT_TIME, nullptr);
            webkit_policy_decision_ignore(decision);
            return TRUE;
        }

        webkit_policy_decision_use(decision);
        return TRUE;
    }

    void init_web_view(GtkWidget *window)
    {
        WebKitUserContentManager *ucm = webkit_user_content_manager_new();
        WebKitWebContext *context = webkit_web_context_new();

        webkit_web_context_register_uri_scheme(
            context, "app", [](WebKitURISchemeRequest *r, gpointer d) { app_scheme_request_cb(r, d); }, nullptr,
            nullptr);

        webkit_user_content_manager_register_script_message_handler(ucm, "handler");
        g_signal_connect(ucm, "script-message-received::handler", G_CALLBACK(on_js_message), nullptr);

        platform.web_view = WEBKIT_WEB_VIEW(
            g_object_new(WEBKIT_TYPE_WEB_VIEW, "web-context", context, "user-content-manager", ucm, nullptr));

        g_object_unref(ucm);
        g_object_unref(context);
        g_signal_connect(platform.web_view, "decide-policy", G_CALLBACK(on_decide_policy), nullptr);
        g_signal_connect(platform.web_view, "create", G_CALLBACK(on_create_web_view), nullptr);
        gtk_container_add(GTK_CONTAINER(window), GTK_WIDGET(platform.web_view));

        auto uri = acul::string("app://") + ctx->start_path;
        webkit_web_view_load_uri(platform.web_view, uri.c_str());

#ifndef NDEBUG
        g_signal_connect(window, "key-press-event", G_CALLBACK(+[](GtkWidget *, GdkEventKey *e, gpointer) -> gboolean {
                             const guint ctrl = (e->state & GDK_CONTROL_MASK);
                             const guint shift = (e->state & GDK_SHIFT_MASK);
                             if (e->keyval == GDK_KEY_F12 ||
                                 (ctrl && shift && (e->keyval == GDK_KEY_i || e->keyval == GDK_KEY_I)))
                             {
                                 WebKitWebInspector *inspector = webkit_web_view_get_inspector(platform.web_view);
                                 webkit_web_inspector_show(inspector);
                                 return TRUE;
                             }
                             return FALSE;
                         }),
                         nullptr);
#endif
    }

    void deliver_message(const acul::string &json)
    {
        if (!platform.web_view) return;
        auto *uri = webkit_web_view_get_uri(platform.web_view);
        if (!uri || !g_str_has_prefix(uri, "app:///")) return;
        acul::string script = acul::format("window.__alwf_receive?.(%s);", json.c_str());
        webkit_web_view_evaluate_javascript(platform.web_view, script.c_str(), -1, nullptr, nullptr, nullptr, nullptr,
                                            nullptr);
    }

    void destroy_platform() { platform.web_view = nullptr; }
} // namespace alwf
