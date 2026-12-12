#pragma once

#include <webkit2/webkit2.h>

namespace alwf
{
    extern struct linux_platform_data
    {
        WebKitWebView *web_view = nullptr;
    } platform;
} // namespace alwf