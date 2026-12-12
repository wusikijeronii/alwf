#include <acul/cstring.hpp>
#include <acul/string/utils.hpp>
#include <alwf/i18n.hpp>
#include <locale.h>
#include <stdlib.h>
#ifdef _WIN32
    #include <winnls.h>
#endif

namespace alwf::locales
{
    using acul::string;
    void setup_i18n(const string &locale)
    {
#ifdef _WIN32
        // Synchronize Win32 and CRT environments; inherited LC_ALL must not override the catalog.
        SetEnvironmentVariableA("LC_ALL", nullptr);
        _putenv_s("LC_ALL", "");
        SetEnvironmentVariableA("LC_MESSAGES", locale.c_str());
        _putenv_s("LC_MESSAGES", locale.c_str());
        SetEnvironmentVariableA("LANGUAGE", locale.c_str());
        _putenv_s("LANGUAGE", locale.c_str());

        const auto wlocale = acul::utf8_to_utf16(locale);
        _configthreadlocale(_ENABLE_PER_THREAD_LOCALE);
        const auto localeId = LocaleNameToLCID(reinterpret_cast<LPCWSTR>(wlocale.c_str()), LOCALE_ALLOW_NEUTRAL_NAMES);
        if (localeId != 0u) SetThreadLocale(localeId);
        // Notify libintl as well: changing LANGUAGE alone leaves cached translations active.
        setlocale(LC_MESSAGES, locale.c_str());
#else
        setenv("LANGUAGE", locale.c_str(), 1);
        // GNU gettext ignores LANGUAGE in the C/POSIX locale, including C.UTF-8.
        const char *messages = setlocale(LC_MESSAGES, "");
        if (!messages || acul::strcmp(messages, "C") == 0 || acul::strcmp(messages, "POSIX") == 0 ||
            (messages[0] == 'C' && messages[1] == '.'))
            setlocale(LC_MESSAGES, "en_US.UTF-8");
#endif
    }

    void bind_domain(const char *domain, const string &directory)
    {
#ifdef _WIN32
        const auto wide = acul::utf8_to_utf16(directory);
        wbindtextdomain(domain, reinterpret_cast<LPCWSTR>(wide.c_str()));
#else
        bindtextdomain(domain, directory.c_str());
#endif
        bind_textdomain_codeset(domain, "UTF-8");
        textdomain(domain);
    }

    string get_user_language(const char **pLanguages, size_t count)
    {
        auto find_supported = [pLanguages, count](const string &language) -> string {
            for (size_t i = 0; i < count; ++i)
                if (language == pLanguages[i]) return pLanguages[i];
            return {};
        };

#ifdef _WIN32
        wchar_t locale_name[LOCALE_NAME_MAX_LENGTH]{};
        wchar_t language_name[LOCALE_NAME_MAX_LENGTH]{};
        if (GetUserDefaultLocaleName(locale_name, LOCALE_NAME_MAX_LENGTH) > 0 &&
            GetLocaleInfoEx(locale_name, LOCALE_SISO639LANGNAME, language_name, LOCALE_NAME_MAX_LENGTH) > 0)
        {
            const auto language =
                acul::utf16_to_utf8(acul::u16string(reinterpret_cast<const char16_t *>(language_name)));
            if (auto supported = find_supported(language); !supported.empty()) return supported;
        }
#endif

        const char *resolved_locale = setlocale(LC_MESSAGES, "");
        string shell_locale = resolved_locale ? resolved_locale : "";
        size_t language_end = shell_locale.size();
        for (const char *separator : {"_", ".", "-"})
        {
            const size_t position = shell_locale.find(separator);
            if (position != SIZE_MAX && position < language_end) language_end = position;
        }
        const string short_locale = shell_locale.substr(0, language_end);
        if (auto supported = find_supported(short_locale); !supported.empty()) return supported;
        return count > 0 ? pLanguages[0] : string{};
    }
} // namespace alwf::locales
