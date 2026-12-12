#pragma once

#include <WebView2.h>
#include <acul/scalars.hpp>
#include <wrl/client.h>

namespace alwf
{
    extern struct win32_platform_data
    {
        u64 generation = 0;
        Microsoft::WRL::ComPtr<ICoreWebView2Controller> web_view_controller = nullptr;
        Microsoft::WRL::ComPtr<ICoreWebView2> web_view = nullptr;
        Microsoft::WRL::ComPtr<ICoreWebView2Environment> web_view_environment = nullptr;
    } platform;
} // namespace alwf