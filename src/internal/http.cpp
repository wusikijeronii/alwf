#include <acul/log.hpp>
#include <acul/cstring.hpp>
#include "framework.hpp"

namespace alwf
{
    static bool equal_name(const acul::string &a, const acul::string &b)
    {
        if (a.size() != b.size()) return false;
        auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; };
        for (size_t i = 0; i < a.size(); ++i)
            if (lower(a[i]) != lower(b[i])) return false;
        return true;
    }

    static bool valid_value(const acul::string &value)
    {
        for (unsigned char c : value)
            if ((c < 32 && c != '\t') || c == 127) return false;
        return true;
    }

    static bool valid_header(const acul::string &name, const acul::string &value)
    {
        if (name.empty() || equal_name(name, "Content-Length") || equal_name(name, "Content-Type") ||
            equal_name(name, "Transfer-Encoding"))
            return false;
        for (unsigned char c : name)
            if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') && !(c >= '0' && c <= '9') &&
                (!c || !acul::strrchr("!#$%&'*+-.^_`|~", c)))
                return false;
        return valid_value(value);
    }

    bool http_headers::add(const acul::string &name, const acul::string &value)
    {
        if (!valid_header(name, value)) return false;
        _entries.push_back(entry{name, value});
        return true;
    }

    bool http_headers::set(const acul::string &name, const acul::string &value)
    {
        if (!valid_header(name, value)) return false;
        entry replacement{name, value};
        for (auto it = _entries.begin(); it != _entries.end();)
            if (equal_name(it->name, replacement.name)) it = _entries.erase(it);
            else ++it;
        _entries.push_back(acul::move(replacement));
        return true;
    }

    acul::string http_headers::get(const acul::string &name) const
    {
        for (const auto &item : _entries)
            if (equal_name(item.name, name)) return item.value;
        return {};
    }

    const char *reason_phrase(http_status status)
    {
        switch (status)
        {
            case http_status::ok:
                return "OK";
            case http_status::created:
                return "Created";
            case http_status::accepted:
                return "Accepted";
            case http_status::no_content:
                return "No Content";
            case http_status::bad_request:
                return "Bad Request";
            case http_status::unauthorized:
                return "Unauthorized";
            case http_status::forbidden:
                return "Forbidden";
            case http_status::not_found:
                return "Not Found";
            case http_status::method_not_allowed:
                return "Method Not Allowed";
            case http_status::conflict:
                return "Conflict";
            case http_status::payload_too_large:
                return "Payload Too Large";
            case http_status::unsupported_media_type:
                return "Unsupported Media Type";
            case http_status::unprocessable_content:
                return "Unprocessable Content";
            case http_status::internal_server_error:
                return "Internal Server Error";
            case http_status::not_implemented:
                return "Not Implemented";
            case http_status::service_unavailable:
                return "Service Unavailable";
            default:
                return "Unknown";
        }
    }

    http_method parse_method(const char *method)
    {
        if (method)
        {
            if (!acul::strcmp(method, "GET")) return http_method::get;
            if (!acul::strcmp(method, "POST")) return http_method::post;
            if (!acul::strcmp(method, "PUT")) return http_method::put;
            if (!acul::strcmp(method, "DELETE")) return http_method::del;
        }
        return http_method::unsupported;
    }

    http_json_response *json_error(http_status status, const char *message)
    {
        rapidjson::Document d;
        d.SetObject();
        auto &a = d.GetAllocator();
        d.AddMember("success", false, a);
        d.AddMember("error", rapidjson::Value(message, a), a);
        auto *res = acul::alloc<http_json_response>(acul::move(d));
        res->status = status;
        return res;
    }

    http_response *no_content()
    {
        auto *res = acul::alloc<http_binary_response>();
        res->status = http_status::no_content;
        return res;
    }

    static response_result error(const http_request &req, http_status status)
    {
        auto accept = req.get_header(ACUL_C_STR("Accept"));
        auto xrw = req.get_header(ACUL_C_STR("X-Requested-With"));
        const char *message = reason_phrase(status);
        if (acul::find_insensitive_case(accept, "application/json") != acul::string::npos || equal_name(xrw, "fetch") ||
            equal_name(xrw, "XMLHttpRequest"))
            return response_result(json_error(status, message));
        auto *res = acul::alloc<http_text_response>(message, "text/plain");
        res->status = status;
        return response_result(res);
    }

    response_result dispatch_request(const http_request &req)
    {
        try
        {
            acul::string allow;
            if (ctx->router)
            {
                auto &r = *ctx->router;
                struct route
                {
                    http_method method;
                    const char *name;
                    router::route_store &store;
                };
                const route routes[] = {{http_method::get, "GET", r.get},
                                        {http_method::post, "POST", r.post},
                                        {http_method::put, "PUT", r.put},
                                        {http_method::del, "DELETE", r.del}};
                for (const auto &item : routes)
                {
                    auto it = item.store.find(req.path);
                    if (it == item.store.end()) continue;
                    if (req.method == item.method)
                    {
                        response_result result(it->second(req));
                        auto *res = result.response;
                        if (!res || (res->size() && !res->data()) ||
                            (res->content_type && !valid_value(res->content_type)) ||
                            static_cast<u16>(res->status) < 200 || static_cast<u16>(res->status) > 599)
                            return error(req, http_status::internal_server_error);
                        return result;
                    }
                    if (!allow.empty()) allow += ", ";
                    allow += item.name;
                }
            }
            if (allow.empty())
            {
                if (auto *asset = load_static_file(req.path))
                {
                    if (req.method == http_method::get) return response_result(asset, true);
                    allow = "GET";
                }
            }
            if (allow.empty()) return error(req, http_status::not_found);
            auto result = error(req, http_status::method_not_allowed);
            result.response->headers.set("Allow", allow);
            return result;
        }
        catch (...)
        {
            LOG_ERROR("Failed to process ALWF request");
            return error(req, http_status::internal_server_error);
        }
    }
} // namespace alwf
