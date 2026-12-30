#include <acul/io/fs/file.hpp>
#include <alwf/alwf.hpp>
#include <acul/io/fs/cstdio.hpp>
#include <acul/thread.hpp>

using namespace alwf;

int main(int argc, char **argv)
{
    acul::string bridge, test;
    if (!acul::fs::read_text("../src/alwf.js", bridge) || !acul::fs::read_text("src/webview.js", test)) return 2;
    if (argc > 1) test = acul::string("window.checkAssets=true;") + test;
    router routes;
    handler_router handlers;
    bool passed = false;
    acul::thread worker;
    routes.get["/"] = [&](const http_request &) {
        return acul::alloc<http_text_response>(acul::string("<!doctype html><meta charset=utf-8><script>") + bridge +
                                               "\n" + test + "</script>");
    };
    routes.get["/status"] = [](const http_request &req) -> http_response * {
        if (req.query == "204") return no_content();
        for (int code : {200, 201, 202, 400, 403, 404, 409, 422, 500})
        {
            if (req.query != acul::to_string(code)) continue;
            auto *res = acul::alloc<http_json_response>("{\"test\":true}");
            res->status = static_cast<http_status>(code);
            auto &h = res->headers;
            h.add("X-Test", "first");
            h.add("x-test", "second");
            h.set("X-Test", "ok");
            if (h.get("x-test") != "ok" || h.add("Bad Name", "x") || h.set("X-Test", "a\r\nb") ||
                h.set("content-length", "1"))
                res->status = http_status::internal_server_error;
            return res;
        }
        return nullptr;
    };
    routes.get["/exception"] = [](const http_request &) -> http_response * { throw 1; };
    routes.get["/empty"] = [](const http_request &) { return acul::alloc<http_binary_response>(); };
    routes.post["/echo"] = [](const http_request &req) -> http_response * {
        if (req.get_header(ACUL_C_STR("X-Session")) != "42") return json_error(http_status::bad_request, "header");
        acul::vector<char> bytes(req.body.begin(), req.body.end());
        return acul::alloc<http_binary_response>(acul::move(bytes));
    };
    handlers["worker"] = [&](const rapidjson::Value &) {
        if (worker.joinable()) return;
        worker = acul::thread([ui = acul::this_thread::get_id()] {
            for (int i = 1; i <= 3; ++i)
            {
                get_disposal_queue().emplace_mt([ui, i] {
                    if (acul::this_thread::get_id() != ui) return;
                    rapidjson::Document d;
                    d.SetObject();
                    d.AddMember("handler", "progress", d.GetAllocator());
                    d.AddMember("data", i, d.GetAllocator());
                    send_json_to_frontend(d);
                });
            }
            mark_host_refresh_request();
        });
    };
    handlers["done"] = [&](const rapidjson::Value &msg) {
        if (msg.HasMember("result") && msg["result"].IsString())
        {
            acul::fprintf(stderr, "WebView: %s\n", msg["result"].GetString());
            passed = acul::string(msg["result"].GetString()) == "ok";
        }
        close_window();
    };
    options opt;
    opt.title = "ALWF integration";
    opt.router = &routes;
    opt.handler_router = &handlers;
    if (argc > 1) opt.static_assets = argv[1];
    for (int cycle = 0; cycle < 2; ++cycle)
    {
        passed = false;
        init(opt);
        get_disposal_queue().enable_mt();
        run();
        if (worker.joinable()) worker.join();
        get_disposal_queue().emplace_mt([&] { passed = false; });
        shutdown();
        if (!passed) return 1;
    }
    return 0;
}
