#pragma once
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <mutex>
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

    // ANSI escape codes used for colored terminal output
    namespace Color
    {
        inline constexpr const char* Reset = "\x1b[0m";
        inline constexpr const char* Bold = "\x1b[1m";
        inline constexpr const char* Gray = "\x1b[90m";
        inline constexpr const char* LightGray = "\x1b[37m";
        inline constexpr const char* Red = "\x1b[31m";
        inline constexpr const char* Green = "\x1b[32m";
        inline constexpr const char* Yellow = "\x1b[33m";
        inline constexpr const char* Magenta = "\x1b[35m";
        inline constexpr const char* Cyan = "\x1b[36m";
        inline constexpr const char* BoldRed = "\x1b[1;31m";
        inline constexpr const char* WhiteOnRed = "\x1b[1;37;41m";
    }

    // returns the ANSI color sequence for a log type
    inline constexpr const char* GetLogTypeColor(LogType type)
    {
        switch (type)
        {
        case LogType::Log:
            return Color::LightGray;
        case LogType::Info:
            return Color::Green;
        case LogType::Warn:
            return Color::Yellow;
        case LogType::Fatal:
            return Color::WhiteOnRed;
        case LogType::Validation:
            return Color::Magenta;
        case LogType::Error:
            return Color::BoldRed;
        }
        return Color::Reset;
    }

    // returns a short, fixed-width label for a log type
    inline constexpr const char* GetLogTypeName(LogType type)
    {
        switch (type)
        {
        case LogType::Log:
            return "LOG  ";
        case LogType::Info:
            return "INFO ";
        case LogType::Warn:
            return "WARN ";
        case LogType::Fatal:
            return "FATAL";
        case LogType::Validation:
            return "VALID";
        case LogType::Error:
            return "ERROR";
        }
        return "?????";
    }

    namespace Internal
    {
        inline std::atomic<LogCallback> s_LogCallback = nullptr;
        inline std::mutex s_LogMutex;
        inline void SetLogCallback(LogCallback callback)
        {
            s_LogCallback.store(callback);
        }
    }

    // ready-made callback that prints colored output to the terminal
    // (warnings and worse go to stderr, everything else to stdout)
    inline void ColoredConsoleLogCallback(LogType type, const char* msg)
    {
        const bool isProblem =
            type == LogType::Warn || type == LogType::Error || type == LogType::Fatal || type == LogType::Validation;
        std::FILE* stream = isProblem ? stderr : stdout;

        std::fprintf(
            stream,
            "%s[%s]%s %s%s%s\n",
            GetLogTypeColor(type),
            GetLogTypeName(type),
            Color::Reset,
            GetLogTypeColor(type),
            msg,
            Color::Reset
        );
        std::fflush(stream);
    }

    // log to the callback supplied above
    template <typename... Args>
    inline void Log(LogType type, std::format_string<Args...> fmt, Args&&... args)
    {
        // check if the log callback is valid, if not then dont do anything
        if (!Internal::s_LogCallback)
        {
            return;
        }

        // INFO: message may outlive temporary given to the callback
        std::string message = std::format(fmt, std::forward<Args>(args)...);

        std::lock_guard<std::mutex> lock(Internal::s_LogMutex);
        auto callback = Internal::s_LogCallback.load(std::memory_order_acquire);

        // 2. Check for null and invoke the local copy
        if (callback)
        {
            (*callback)(type, message.c_str());
        }
    }

    // sets the process-wide callback that receives every log message
    inline void SetLogCallback(LogCallback callback)
    {
        Internal::SetLogCallback(callback);
        if (callback)
        {
            Log(LogType::Info, "Enabled log callback");
        }
    }
}

#define RAIL_ASSERT_LOG_CALLBACK() assert(::Rail::Internal::s_LogCallback)

#ifdef NDEBUG
#define RAIL_ASSERT(x, ...)                                                                                            \
    do                                                                                                                 \
    {                                                                                                                  \
    } while (0)
#else
// _Exit rather than exit: an assert can fire on several worker threads at once, and exit run twice, or while other
// threads still use the globals it destroys, can crash instead of exiting
#define RAIL_ASSERT(x, ...)                                                                                            \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(x))                                                                                                      \
        {                                                                                                              \
            ::Rail::Log(::Rail::LogType::Validation, __VA_ARGS__);                                                     \
            std::_Exit(EXIT_FAILURE);                                                                                  \
        }                                                                                                              \
    } while (0)
#endif

#define RAIL_LOG(...) ::Rail::Log(::Rail::LogType::Log, __VA_ARGS__)
#define RAIL_INFO(...) ::Rail::Log(::Rail::LogType::Info, __VA_ARGS__)
#define RAIL_WARN(...) ::Rail::Log(::Rail::LogType::Warn, __VA_ARGS__)
#define RAIL_FATAL(...) ::Rail::Log(::Rail::LogType::Fatal, __VA_ARGS__)
#define RAIL_VALIDATION(...) ::Rail::Log(::Rail::LogType::Validation, __VA_ARGS__)
#define RAIL_ERROR(...) ::Rail::Log(::Rail::LogType::Error, __VA_ARGS__)
