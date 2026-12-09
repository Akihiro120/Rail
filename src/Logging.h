#pragma once
#include <cassert>
#include <format>
#include <memory>
#include <string>

namespace Rail
{
    enum class LogType
    {
        Log,
        Info,
        Warn,
        Fatal,
        Validation,
        Error
    };

    // A global ptr to the log callback
    using LogCallback = void (*)(Rail::LogType type, const char* msg);

    namespace Internal
    {
        inline LogCallback s_LogCallback = nullptr;
        inline void SetLogCallback(LogCallback callback)
        {
            s_LogCallback = callback;
        }
    }

    // log to the callback supplied above
    template <typename... Args> static void Log(LogType type, std::format_string<Args...> fmt, Args&&... args)
    {
        // check if the log callback is valid, if not then dont do anything
        if (!Internal::s_LogCallback)
        {
            return;
        }

        // INFO: message may outlive temporary given to the callback
        std::string message = std::format(fmt, std::forward<Args>(args)...);
        (*Internal::s_LogCallback)(type, message.c_str());
    }
}

#define RAIL_ASSERT_LOG_CALLBACK() assert(Rail::s_LogCallback);

#define RAIL_ASSERT(x, ...)                                                                                            \
    {                                                                                                                  \
        do                                                                                                             \
        {                                                                                                              \
            if (!x)                                                                                                    \
            {                                                                                                          \
                ::Rail::Log(::Rail::LogType::Validation, __VA_ARGS__);                                                 \
                std::exit(EXIT_FAILURE);                                                                               \
            }                                                                                                          \
        } while (0);                                                                                                   \
    }

#define RAIL_LOG(...) ::Rail::Log(::Rail::LogType::Log, __VA_ARGS__)
#define RAIL_INFO(...) ::Rail::Log(::Rail::LogType::Info, __VA_ARGS__)
#define RAIL_WARN(...) ::Rail::Log(::Rail::LogType::Warn, __VA_ARGS__)
#define RAIL_FATAL(...) ::Rail::Log(::Rail::LogType::Fatal, __VA_ARGS__)
#define RAIL_VALIDATION(...) ::Rail::Log(Rail::LogType::Validation, __VA_ARGS__)
#define RAIL_ERROR(...) ::Rail::Log(Rail::LogType::Error, __VA_ARGS__)
