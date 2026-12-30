#include "framework.hpp"
#include <acul/assert.hpp>
#include <acul/io/path.hpp>
#include <acul/log.hpp>
#include <acul/string/utils.hpp>

namespace alwf
{
    context *ctx = nullptr;

    enum class http_response_kind
    {
        text,
        binary,
        json
    };

    struct mime_info
    {
        const char *ct;
        http_response_kind kind;
    };

    static const acul::hashmap<acul::string, mime_info> g_mime_types{
        {"html", {"text/html", http_response_kind::text}},
        {"css", {"text/css", http_response_kind::text}},
        {"js", {"application/javascript", http_response_kind::text}},
        {"txt", {"text/plain", http_response_kind::text}},
        {"svg", {"image/svg+xml", http_response_kind::text}},
        {"json", {"application/json", http_response_kind::json}},

        {"jpg", {"image/jpeg", http_response_kind::binary}},
        {"jpeg", {"image/jpeg", http_response_kind::binary}},
        {"png", {"image/png", http_response_kind::binary}},
        {"gif", {"image/gif", http_response_kind::binary}},
        {"webp", {"image/webp", http_response_kind::binary}}};

    static http_response *build_response_from_buffer(const acul::string &path, acul::vector<char> &&buffer)
    {
        acul::string ext = acul::get_extension(path);
        if (!ext.empty() && ext[0] == '.') ext.erase(0, 1);
        for (char &c : ext) c = acul::to_lower(c);

        const mime_info *mi = nullptr;
        if (auto it = g_mime_types.find(ext); it != g_mime_types.end()) mi = &it->second;
        const char *ct = mi ? mi->ct : "application/octet-stream";

        if (mi && mi->kind == http_response_kind::json)
        {
            acul::string s(buffer.data(), buffer.size());
            return acul::alloc<http_json_response>(acul::move(s), ct);
        }

        if (mi && mi->kind == http_response_kind::text)
        {
            acul::string s(buffer.data(), buffer.size());
            return acul::alloc<http_text_response>(acul::move(s), ct);
        }

        return acul::alloc<http_binary_response>(acul::move(buffer), ct);
    }

    static http_response *build_static_error_response(const char *message)
    {
        LOG_ERROR("%s", message);
        auto *res = acul::alloc<http_text_response>(message, "text/plain");
        res->status = http_status::internal_server_error;
        return res;
    }

    http_response *load_static_file_from_umlib(const acul::string &path)
    {
        ACUL_ASSERT(ctx && "context is not initialized");
        if (!ctx->static_assets_loaded || !ctx->static_library) return nullptr;

        acul::string normalized = path;
        while (!normalized.empty() && normalized.front() == '/') normalized.erase(normalized.begin());
        if (normalized.empty()) return nullptr;

        auto *node = ctx->static_library->get_node(acul::path(normalized));
        if (!node || node->is_directory()) return nullptr;
        acul::vector<char> segment;
        umbf::payload_view payload;
        struct restore_resolver
        {
            class umbf::registry::resolver *previous;
            ~restore_resolver()
            {
                if (previous != umbf::registry::resolver) umbf::registry::resolver = previous;
            }
        } restore{umbf::registry::resolver};
        // An application already using the default codec can read assets without
        // changing the process-wide resolver while a worker decodes other files.
        if (!restore.previous ||
            restore.previous->get_segment_codec(UMBF_SEGMENT_COMPRESSED) != &umbf::registry::segment_compress_codec)
            umbf::registry::resolver = &ctx->static_resolver;
        auto result = umbf::read_block(ctx->static_map, node->index, segment, payload);
        if (!result.success() || payload.signature != umbf::sign_block::raw)
            return build_static_error_response("failed to read static asset data from umlib");
        acul::vector<char> buffer(payload.data, payload.data + static_cast<size_t>(payload.size));
        return build_response_from_buffer(path, acul::move(buffer));
    }

    http_response *load_static_file(const acul::string &path)
    {
        ACUL_ASSERT(ctx && "Context is not initialized");
        auto &cache = ctx->file_cache;
        if (auto it = cache.find(path); it != cache.end()) return it->second.get();

        http_response *raw = load_static_file_from_umlib(path);
        if (!raw) return nullptr;

        cache.emplace(path, acul::unique_ptr<http_response>(raw));
        return raw;
    }
} // namespace alwf
