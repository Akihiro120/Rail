#pragma once
#include <cassert>
#include <format>
#include <memory>

namespace Rail
{
    enum class LogType
    {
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
        inline std::unique_ptr<LogCallback> s_LogCallback = nullptr;
        inline void SetLogCallback(std::unique_ptr<LogCallback> callback)
        {
            s_LogCallback = std::move(callback);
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

#define RAIL_INFO(...) ::Rail::Log(LogType::Info, __VA_ARGS__)
#define RAIL_WARN(...) ::Rail::Log(LogType::Warn, __VA_ARGS__)
#define RAIL_FATAL(...) ::Rail::Log(LogType::Fatal, __VA_ARGS__)
#define RAIL_VALIDATION(...) ::Rail::Log(LogType::Validation, __VA_ARGS__)
#define RAIL_ERROR(...) ::Rail::Log(LogType::Error, __VA_ARGS__)
