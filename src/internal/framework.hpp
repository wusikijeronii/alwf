#pragma once

#include <acul/point.hpp>
#include <alwf/alwf.hpp>
#include <umbf/umbf.hpp>

#ifdef _WIN32
    #include <awin/awin.hpp>
using ALWF_PLATFORM_WINDOW = awin::window;
#else
    #include <gtk/gtk.h>
using ALWF_PLATFORM_WINDOW = GtkWidget;
#endif

namespace alwf
{
#ifdef _WIN32
    void init_web_view(ALWF_PLATFORM_WINDOW *window, const char *data_dir);
#else
    void init_web_view(ALWF_PLATFORM_WINDOW *window);
#endif
    void destroy_platform();
    void on_resize(ALWF_PLATFORM_WINDOW *window, acul::point<i32> size);
    void on_move();

    http_response *load_static_file(const acul::string &path);

    struct response_result
    {
        http_response *response;
        acul::unique_ptr<http_response> owner;
        explicit response_result(http_response *res, bool cached = false) : response(res), owner(cached ? nullptr : res)
        {
        }
    };

    http_method parse_method(const char *method);
    response_result dispatch_request(const http_request &req);
    const char *reason_phrase(http_status status);
    void dispatch_message(const char *json);
    void deliver_message(const acul::string &json);

    void parse_request_url(const acul::string &uri, http_request &request);

    using file_cache = acul::hashmap<acul::string, acul::unique_ptr<http_response>>;

    extern struct context
    {
        acul::string static_assets;
        acul::string start_path = "/";
        alwf::router *router;
        alwf::handler_router *handler_router;
        alwf::file_cache file_cache;

        struct static_resolver final : umbf::registry::resolver
        {
            umbf::registry::hashmap_resolver local;
            class umbf::registry::resolver *fallback = nullptr;

            const umbf::registry::block_stream *get_block_stream(u32 signature) override
            {
                if (const auto *stream = local.get_block_stream(signature)) return stream;
                return fallback ? fallback->get_block_stream(signature) : nullptr;
            }
            const umbf::registry::segment_codec *get_segment_codec(u32 signature) override
            {
                if (const auto *codec = local.get_segment_codec(signature)) return codec;
                return fallback ? fallback->get_segment_codec(signature) : nullptr;
            }
        } static_resolver;
        bool static_assets_loaded = false;
        umbf::read_descriptor static_map;
        acul::unique_ptr<umbf::library> static_library;
    } *ctx;
} // namespace alwf
