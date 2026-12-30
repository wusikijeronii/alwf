#include <acul/io/fs/file.hpp>
#include <alwf/i18n.hpp>
#include <alwf/alwf.hpp>
#include <templates/api.hpp>
#include <templates/start.hpp>
#include "handlers.hpp"

int main(int argc, char **argv)
{
    alwf::router router;
    router.get["/"] = [](const alwf::http_request &) { return acul::alloc<alwf::http_text_response>(ahtt::start::render()); };
    router.get["/api"] = [](const alwf::http_request &) { return acul::alloc<alwf::http_text_response>(ahtt::api::render()); };

    router.get["/api/health"] = [](const alwf::http_request &) {
        auto *response = acul::alloc<alwf::http_json_response>(R"({"ready":true})");
        response->headers.set("Cache-Control", "no-store");
        return response;
    };

    alwf::handler_router api_router;
    api_router.emplace("api-demo", api_message);

    alwf::options opt;
    // Window
    opt.title = "Hello, Alwf!";
    opt.width = 1200;
    opt.height = 800;

    acul::path current_path = acul::fs::get_executable_directory();
    // i18n (Actually not used in this example)
    const char *languages[] = {"en", "ru"};
    opt.languages = languages;
    opt.language_count = 2;
    opt.gettext_domain = "app";
    acul::string locales_path = current_path / "locales";
    opt.locales_dir = locales_path.c_str();

    // Public files
    acul::string static_assets = current_path / ALWF_STATIC_ASSETS_NAME;
    opt.static_assets = static_assets.c_str();

    // Navigation
    opt.router = &router;
    opt.handler_router = &api_router;

    alwf::init(opt);
    alwf::run();
    alwf::shutdown();

    return 0;
}