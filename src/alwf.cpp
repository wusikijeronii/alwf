#include <acul/cstring.hpp>
#include <acul/log.hpp>
#include <acul/task.hpp>
#include <alwf/alwf.hpp>
#include <alwf/i18n.hpp>
#include "internal/framework.hpp"
#ifdef _WIN32
    #include <awin/native_access.hpp>
#endif

namespace alwf
{
    void send_json_to_frontend(const rapidjson::Value &json)
    {
        rapidjson::StringBuffer buf;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buf);
        if (json.Accept(writer)) deliver_message(acul::string(buf.GetString(), buf.GetSize()));
    }

    void dispatch_message(const char *json)
    {
        if (!ctx || !ctx->handler_router || !json) return;
        rapidjson::Document doc;
        doc.Parse(json);
        if (doc.HasParseError() || !doc.IsObject() || !doc.HasMember("handler") || !doc["handler"].IsString()) return;
        const auto &key = doc["handler"];
        acul::string name(key.GetString(), key.GetStringLength());
        if (name.empty() || acul::memchr(name.c_str(), 0, name.size())) return;
        auto it = ctx->handler_router->find(name);
        if (it == ctx->handler_router->end()) return;
        try
        {
            it->second(doc);
        }
        catch (...)
        {
            LOG_ERROR("ALWF message handler failed");
        }
    }

    static struct runtime
    {
        ALWF_PLATFORM_WINDOW *window = nullptr;
#ifdef _WIN32
        acul::events::dispatcher ed;
        bool window_library_initialized = false;
#else
        GSource *queue_source = nullptr;
#endif
        acul::disposal_queue dq;
        acul::task::service_dispatch sd;
        acul::log::log_service *logsvc = nullptr;
    } *rt = nullptr;

    acul::disposal_queue &get_disposal_queue() { return rt->dq; }

    void mark_host_refresh_request()
    {
        if (!rt) return;
#ifdef _WIN32
        awin::push_empty_event();
#else
        if (rt->queue_source) g_source_set_ready_time(rt->queue_source, 0);
#endif
    }

    static void flush_queue()
    {
        while (!rt->dq.is_empty())
        {
            try
            {
                rt->dq.flush();
            }
            catch (...)
            {
                LOG_ERROR("ALWF disposal queue callback failed");
                // A throwing main-queue callback remains in its batch. Do not retry it forever.
                if (!rt->dq.is_main_queue_empty()) rt->dq.discard();
            }
        }
    }

    static void setup_i18n(const options &opt)
    {
        if (!opt.languages) return;
        if (opt.language_count > 0)
            alwf::locales::setup_i18n(alwf::locales::get_user_language(opt.languages, opt.language_count));
        alwf::locales::bind_domain(opt.gettext_domain, opt.locales_dir);
    }

#ifdef _WIN32
    static awin::window_flags map_awin_flags(window_flags f)
    {
        using B = awin::window_flags;
        awin::window_flags out{};
        if (f & window_flags::decorated) out |= B::decorated | B::maximize_box;
        if (f & window_flags::resizable) out |= B::resizable;
        if (f & window_flags::minimize_box) out |= B::minimize_box;
        return out;
    }
#else
    static void apply_gtk_flags(GtkWidget *w, window_flags f)
    {
        gtk_window_set_decorated(GTK_WINDOW(w), (f & window_flags::decorated) != 0);
        gtk_window_set_resizable(GTK_WINDOW(w), (f & window_flags::resizable) != 0);
    }
#endif

    static ALWF_PLATFORM_WINDOW *init_window(const options &opt)
    {
#ifdef _WIN32
        awin::init_config cfg;
        cfg.events_dispatcher = &rt->ed;
        cfg.log_service = rt->logsvc;
        cfg.logger = acul::log::get_default_logger();
        awin::init_library(cfg);
        rt->window_library_initialized = true;
        awin::window_flags flags = map_awin_flags(opt.flags);
        if (opt.center_on_open) flags |= awin::window_flags::hidden;
        // web_view2 initializes asynchronously. paint an opaque page background
        // while the native window is visible but the web surface is not ready.
        const auto background = awin::make_color_hint(255, 255, 255);
        awin::set_next_window_hints(&background);
        rt->window = acul::alloc<awin::window>(opt.title, opt.width, opt.height, flags);
        rt->ed.bind_event(rt, awin::event_id::resize,
                          [=](const awin::pos_event &e) { on_resize(e.window, e.position); });
        rt->ed.bind_event(rt, awin::event_id::move, [=](const awin::pos_event &e) { on_move(); });
        if (opt.center_on_open)
        {
            const HWND hwnd = awin::native_access::get_hwnd(*rt->window);
            POINT pointer{};
            GetCursorPos(&pointer);
            MONITORINFO monitor{sizeof(MONITORINFO)};
            RECT bounds{};
            if (GetMonitorInfoW(MonitorFromPoint(pointer, MONITOR_DEFAULTTOPRIMARY), &monitor) &&
                GetWindowRect(hwnd, &bounds))
            {
                const auto &work = monitor.rcWork;
                const int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
                const int x = work.left + acul::max(0L, (work.right - work.left - width) / 2);
                const int y = work.top + acul::max(0L, (work.bottom - work.top - height) / 2);
                SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
            ShowWindow(hwnd, SW_SHOWNORMAL);
        }
        awin::update_events();
#else
        gtk_init(nullptr, nullptr);
        GtkWidget *w = gtk_window_new(GTK_WINDOW_TOPLEVEL);
        g_object_ref_sink(w);
        gtk_window_set_default_size(GTK_WINDOW(w), opt.width, opt.height);
        gtk_window_set_title(GTK_WINDOW(w), opt.title);
        apply_gtk_flags(w, opt.flags);
        if (opt.center_on_open) gtk_window_set_position(GTK_WINDOW(w), GTK_WIN_POS_CENTER);
        rt->window = w;
#endif
        return rt->window;
    }

    void init(const options &opt)
    {
        if (rt) throw acul::runtime_error("ALWF is already initialized. call shutdown before init.");
        rt = acul::alloc<runtime>();
        try
        {
            rt->sd.run();
            rt->logsvc = acul::alloc<acul::log::log_service>();
            rt->sd.register_service(rt->logsvc);
#ifdef DNDEBUG
            rt->logsvc->level = acul::log::level::trace;
#else
            rt->logsvc->level = acul::log::level::info;
#endif
            if (opt.log_file)
            {
                auto *logger = rt->logsvc->add_logger<acul::log::file_logger>(
                    "app", opt.log_file, acul::ios_base::out | acul::ios_base::trunc);
                logger->set_pattern("%(ascii_time) %(level_name) %(message)\n");
                acul::log::set_default_logger(logger);
            }
            else
            {
                auto *logger = rt->logsvc->add_logger<acul::log::console_logger>("app");
                logger->set_pattern("%(ascii_time) %(level_name) %(message)\n");
                acul::log::set_default_logger(logger);
            }

            ctx = acul::alloc<context>();
            ctx->start_path = opt.start_path ? opt.start_path : "/";
            ctx->router = opt.router;
            ctx->handler_router = opt.handler_router;
            if (opt.static_assets) ctx->static_assets = opt.static_assets;

            if (!ctx->static_assets.empty())
            {
                umbf::insert_default_block_streams(ctx->static_resolver.local);
                umbf::insert_default_segment_codecs(ctx->static_resolver.local);
                ctx->static_resolver.fallback = umbf::registry::resolver;

                auto *prev_resolver = umbf::registry::resolver;
                umbf::registry::resolver = &ctx->static_resolver;
                try
                {
                    auto result = umbf::create_read_descriptor(ctx->static_assets.c_str(), ctx->static_map);
                    if (result.success() && ctx->static_map.file->type_sign == umbf::sign_block::format::library)
                    {
                        auto entry = ctx->static_map.begin();
                        if (entry && entry->signature == umbf::sign_block::library)
                        {
                            auto block = entry.read();
                            ctx->static_library.reset(static_cast<umbf::library *>(block.release()));
                        }
                    }
                }
                catch (...)
                {
                    umbf::registry::resolver = prev_resolver;
                    throw;
                }
                umbf::registry::resolver = prev_resolver;
                ctx->static_assets_loaded = static_cast<bool>(ctx->static_library);
                if (!ctx->static_assets_loaded) LOG_WARN("failed to load static umlib: %s", ctx->static_assets.c_str());
            }

            LOG_INFO("setup i18n");
            setup_i18n(opt);

            LOG_INFO("init window");
            ALWF_PLATFORM_WINDOW *w = init_window(opt);

            LOG_INFO("init web view");
#ifdef _WIN32
            init_web_view(w, opt.webview_data_dir);
#else
            init_web_view(w);
#endif

#ifndef _WIN32
            // A persistent source coalesces wakeups without polling or reentering flush.
            static GSourceFuncs funcs{nullptr,
                                      nullptr,
                                      [](GSource *source, GSourceFunc, gpointer) -> gboolean {
                                          g_source_set_ready_time(source, -1);
                                          flush_queue();
                                          return G_SOURCE_CONTINUE;
                                      },
                                      nullptr,
                                      nullptr,
                                      nullptr};
            rt->queue_source = g_source_new(&funcs, sizeof(GSource));
            g_source_attach(rt->queue_source, nullptr);
#endif
            LOG_INFO("alwf inited successfully");
        }
        catch (...)
        {
            shutdown();
            throw;
        }
    }

    void run()
    {
        LOG_INFO("run main loop");
#ifdef _WIN32
        ALWF_PLATFORM_WINDOW *w = rt->window;
        while (w && !w->ready_to_close())
        {
            awin::wait_events();
            if (!w->ready_to_close()) flush_queue();
        }
#else
        g_signal_connect(rt->window, "destroy", G_CALLBACK(gtk_main_quit), nullptr);
        gtk_widget_show_all(rt->window);
        gtk_main();
#endif
    }

    void close_window()
    {
#ifdef _WIN32
        ALWF_PLATFORM_WINDOW *w = rt->window;
        if (w) w->ready_to_close(true);
#else
        gtk_main_quit();
#endif
    }

    void minimize_window()
    {
        if (!rt || !rt->window) return;
#ifdef _WIN32
        rt->window->minimize();
#else
        gtk_window_iconify(GTK_WINDOW(rt->window));
#endif
    }

    void activate_window()
    {
        if (!rt || !rt->window) return;
#ifdef _WIN32
        const HWND hwnd = awin::native_access::get_hwnd(*rt->window);
        if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
        SetForegroundWindow(hwnd);
#else
        gtk_window_present(GTK_WINDOW(rt->window));
#endif
    }

    void begin_window_drag()
    {
        if (!rt || !rt->window) return;
#ifdef _WIN32
        if (!(GetAsyncKeyState(VK_LBUTTON) & 0x8000)) return;
        const HWND hwnd = awin::native_access::get_hwnd(*rt->window);
        POINT point{};
        if (!GetCursorPos(&point)) return;
        ReleaseCapture();
        PostMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(point.x, point.y));
#endif
    }

    void set_window_size(int width, int height)
    {
        if (!rt || !rt->window) throw acul::runtime_error("ALWF window is not initialized.");
        if (width <= 0 || height <= 0) throw acul::runtime_error("invalid ALWF window size.");
#ifdef _WIN32
        const HWND hwnd = awin::native_access::get_hwnd(*rt->window);
        RECT outer{}, client{};
        if (!GetWindowRect(hwnd, &outer) || !GetClientRect(hwnd, &client))
            throw acul::runtime_error("could not read ALWF window size.");
        const int current_width = client.right - client.left, current_height = client.bottom - client.top;
        if (width == current_width && height == current_height) return;
        if (!SetWindowPos(hwnd, nullptr, 0, 0, width + outer.right - outer.left - current_width,
                          height + outer.bottom - outer.top - current_height,
                          SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE))
            throw acul::runtime_error("could not resize ALWF window.");
#else
        gtk_window_resize(GTK_WINDOW(rt->window), width, height);
#endif
    }

    void set_window_title(const acul::string &title)
    {
        if (!rt || !rt->window) throw acul::runtime_error("ALWF window is not initialized.");
#ifdef _WIN32
        rt->window->title(title);
#else
        gtk_window_set_title(GTK_WINDOW(rt->window), title.c_str());
#endif
    }

    void shutdown()
    {
        if (!rt) return;
        LOG_INFO("shutdown alwf");
#ifndef _WIN32
        if (rt->queue_source)
        {
            g_source_destroy(rt->queue_source);
            g_source_unref(rt->queue_source);
        }
#endif
        rt->dq.discard();
        destroy_platform();
#ifdef _WIN32
        if (rt->window)
        {
            rt->window->destroy();
            acul::release(rt->window);
            // AWIN posts WM_QUIT when its window is destroyed. ALWF only owns
            // this window session: the caller may still need a native error
            // dialog or another ALWF window on the same thread.
            MSG message{};
            while (PeekMessageW(&message, nullptr, WM_QUIT, WM_QUIT, PM_REMOVE)) {}
        }
        if (rt->window_library_initialized) awin::destroy_library();
#else
        if (rt->window)
        {
            g_signal_handlers_disconnect_by_func(rt->window, (gpointer)gtk_main_quit, nullptr);
            gtk_widget_destroy(rt->window);
            g_object_unref(rt->window);
        }
#endif
        if (ctx) umbf::close_read_descriptor(ctx->static_map);
        acul::release(rt);
        rt = nullptr;
        acul::release(ctx);
        ctx = nullptr;
    }

    void parse_request_url(const acul::string &uri, http_request &request)
    {
        acul::string path;
        acul::string query;

        if (auto qpos = uri.find('?'); qpos != acul::string::npos)
        {
            path = uri.substr(0, qpos);
            query = uri.substr(qpos + 1);
        }
        else
        {
            path = uri;
            query = "";
        }

        request.path = acul::move(path);
        request.query = acul::move(query);
    }

} // namespace alwf
