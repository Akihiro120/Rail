#pragma once
#include <atomic>
#include <cassert>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <format>
#include <initializer_list>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

namespace Rail
{
    // from least to most severe, so levels compare with < and >
    enum class LogType
    {
        Log,
        Info,
        Warn,
        Validation,
        Error,
        Fatal
    };

    // who logged a message: your code, through RAIL_LOG and the other macros, or Rail itself
    enum class LogSource
    {
        App,
        Rail
    };

    // one message, as a LogMessageCallback receives it
    struct LogMessage
    {
        LogType Type;
        LogSource Source;
        std::string_view Text;
    };

    // a callback that receives the type and text of every message that passes the levels
    using LogCallback = void (*)(Rail::LogType type, const char* msg);

    // a callback that also receives where each message came from
    using LogMessageCallback = void (*)(const LogMessage& message);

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
        case LogType::Validation:
            return Color::Magenta;
        case LogType::Error:
            return Color::BoldRed;
        case LogType::Fatal:
            return Color::WhiteOnRed;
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
        case LogType::Validation:
            return "VALID";
        case LogType::Error:
            return "ERROR";
        case LogType::Fatal:
            return "FATAL";
        }
        return "?????";
    }

    namespace Detail
    {
        inline std::atomic<LogCallback> s_LogCallback = nullptr;
        inline std::atomic<LogMessageCallback> s_LogMessageCallback = nullptr;
        inline std::mutex s_LogMutex;

        inline constexpr unsigned LogTypeBit(LogType type)
        {
            return 1u << static_cast<unsigned>(type);
        }

        // Rail's own messages print only if their type is in this set: by default the errors, nothing else
        inline constexpr unsigned DefaultRailLogTypes =
            LogTypeBit(LogType::Validation) | LogTypeBit(LogType::Error) | LogTypeBit(LogType::Fatal);

        // the lowest type of your messages that is passed on, and the set of Rail's types that are
        inline std::atomic<LogType> s_AppLevel = LogType::Log;
        inline std::atomic<unsigned> s_RailTypes = DefaultRailLogTypes;

        // only one callback is used at a time; setting either kind replaces the other
        inline void SetLogCallback(LogCallback callback)
        {
            s_LogMessageCallback.store(nullptr);
            s_LogCallback.store(callback);
        }

        inline void SetLogCallback(LogMessageCallback callback)
        {
            s_LogCallback.store(nullptr);
            s_LogMessageCallback.store(callback);
        }

        inline void SetLogCallback(std::nullptr_t)
        {
            s_LogCallback.store(nullptr);
            s_LogMessageCallback.store(nullptr);
        }

        inline bool HasLogCallback()
        {
            return s_LogCallback.load() != nullptr || s_LogMessageCallback.load() != nullptr;
        }

        inline bool PassesLevel(LogType type, LogSource source)
        {
            if (source == LogSource::Rail)
            {
                return (s_RailTypes.load(std::memory_order_relaxed) & LogTypeBit(type)) != 0;
            }

            return type >= s_AppLevel.load(std::memory_order_relaxed);
        }

        // checks the level before formatting, so a filtered message costs almost nothing. `always` is for asserts,
        // which print whatever the level
        template <typename... Args>
        inline void Log(LogType type, LogSource source, bool always, std::format_string<Args...> fmt, Args&&... args)
        {
            if (!HasLogCallback() || (!always && !PassesLevel(type, source)))
            {
                return;
            }

            // INFO: message may outlive temporary given to the callback
            std::string message = std::format(fmt, std::forward<Args>(args)...);

            std::lock_guard<std::mutex> lock(s_LogMutex);
            if (LogMessageCallback callback = s_LogMessageCallback.load(std::memory_order_acquire))
            {
                callback(LogMessage{.Type = type, .Source = source, .Text = message});
            }
            else if (LogCallback callback = s_LogCallback.load(std::memory_order_acquire))
            {
                callback(type, message.c_str());
            }
        }
    }

    // the lowest type of your own messages that is passed on; lower ones are dropped. the default, LogType::Log, keeps
    // everything
    inline void SetLogLevel(LogType level)
    {
        Detail::s_AppLevel.store(level);
    }

    // Rail's own messages are printed by type. by default only its errors are (Validation, Error and Fatal); these opt
    // in to or out of the rest: Warn for likely mistakes, Info for hints about the schedule, Log for every detail
    template <std::same_as<LogType>... Types>
    inline void EnableRailLogs(Types... types)
    {
        Detail::s_RailTypes.fetch_or((Detail::LogTypeBit(types) | ... | 0u));
    }

    template <std::same_as<LogType>... Types>
    inline void DisableRailLogs(Types... types)
    {
        Detail::s_RailTypes.fetch_and(~(Detail::LogTypeBit(types) | ... | 0u));
    }

    // exactly these types of Rail's messages are printed
    inline void SetRailLogs(std::initializer_list<LogType> types)
    {
        unsigned bits = 0;
        for (LogType type : types)
        {
            bits |= Detail::LogTypeBit(type);
        }
        Detail::s_RailTypes.store(bits);
    }

    inline void EnableAllRailLogs()
    {
        EnableRailLogs(LogType::Log, LogType::Info, LogType::Warn, LogType::Validation, LogType::Error, LogType::Fatal);
    }

    // back to printing only Rail's errors
    inline void ResetRailLogs()
    {
        Detail::s_RailTypes.store(Detail::DefaultRailLogTypes);
    }

    inline bool IsRailLogEnabled(LogType type)
    {
        return (Detail::s_RailTypes.load() & Detail::LogTypeBit(type)) != 0;
    }

    // ready-made callback that prints to the terminal: a timestamp, the type, and the message, with Rail's own messages
    // tagged "rail". warnings and worse are colored and go to stderr, everything else to stdout in the terminal's color
    inline void ColoredConsoleLogCallback(const LogMessage& message)
    {
        const bool isProblem = message.Type >= LogType::Warn;
        std::FILE* stream = isProblem ? stderr : stdout;

        // local time, to the millisecond
        auto now = std::chrono::system_clock::now();
        std::time_t seconds = std::chrono::system_clock::to_time_t(now);
        long long millis = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &seconds);
#else
        localtime_r(&seconds, &local);
#endif

        std::fprintf(
            stream,
            "%s%02d:%02d:%02d.%03lld%s  %s%s%s%s  %s%s%.*s%s\n",
            Color::Gray,
            local.tm_hour,
            local.tm_min,
            local.tm_sec,
            millis,
            Color::Reset,
            Color::Bold,
            GetLogTypeColor(message.Type),
            GetLogTypeName(message.Type),
            Color::Reset,
            message.Source == LogSource::Rail ? "\x1b[90mrail\x1b[0m  " : "",
            isProblem ? GetLogTypeColor(message.Type) : "",
            static_cast<int>(message.Text.size()),
            message.Text.data(),
            Color::Reset
        );
        std::fflush(stream);
    }

    // log to the callback supplied above, as one of your own messages
    template <typename... Args>
    inline void Log(LogType type, std::format_string<Args...> fmt, Args&&... args)
    {
        Detail::Log<Args...>(type, LogSource::App, false, fmt, std::forward<Args>(args)...);
    }

    // sets the process-wide callback that receives every message that passes the levels
    inline void SetLogCallback(LogCallback callback)
    {
        Detail::SetLogCallback(callback);
        Detail::Log(LogType::Info, LogSource::Rail, false, "Enabled log callback");
    }

    inline void SetLogCallback(LogMessageCallback callback)
    {
        Detail::SetLogCallback(callback);
        Detail::Log(LogType::Info, LogSource::Rail, false, "Enabled log callback");
    }

    inline void SetLogCallback(std::nullptr_t)
    {
        Detail::SetLogCallback(nullptr);
    }

    // prints log messages to the terminal, through ColoredConsoleLogCallback. the callback is shared by the whole
    // program, so this replaces one set before
    inline void EnableConsoleLogging()
    {
        SetLogCallback(ColoredConsoleLogCallback);
    }

    // called when Rail has to stop the program, with the reason: a failed assert in a debug build, or a second
    // Rail::Network. the message has already been logged. the program ends when the handler returns, so it's the place
    // to flush logs, write a crash report or break into a debugger
    using FatalHandler = void (*)(const char* message);

    namespace Detail
    {
        inline std::atomic<FatalHandler> s_FatalHandler = nullptr;
        inline std::atomic<bool> s_Failing = false;
        inline thread_local bool t_Failing = false;

        // logs the reason, runs the fatal handler once, and ends the program. _Exit rather than exit: several worker
        // threads can fail at once, and exit run twice, or while other threads still use the globals it destroys, can
        // crash instead of exiting
        [[noreturn]] inline void Fail(LogType type, const std::string& message)
        {
            // a failure inside the handler itself ends the program at once
            if (t_Failing)
            {
                std::_Exit(EXIT_FAILURE);
            }
            t_Failing = true;

            // the first thread to fail handles it; others failing at the same time wait for it to end the program
            if (s_Failing.exchange(true))
            {
                for (;;)
                {
                    std::this_thread::sleep_for(std::chrono::seconds(1));
                }
            }

            Log(type, LogSource::Rail, true, "{}", message);
            if (FatalHandler handler = s_FatalHandler.load())
            {
                handler(message.c_str());
            }
            std::_Exit(EXIT_FAILURE);
        }
    }

    // sets the function called before Rail stops the program; nullptr for none, which is the default
    inline void SetFatalHandler(FatalHandler handler)
    {
        Detail::s_FatalHandler.store(handler);
    }
}

#define RAIL_ASSERT_LOG_CALLBACK() assert(::Rail::Detail::HasLogCallback())

#ifdef NDEBUG
#define RAIL_ASSERT(x, ...)                                                                                            \
    do                                                                                                                 \
    {                                                                                                                  \
    } while (0)
#else
// a failed assert logs its message whatever the levels, runs the fatal handler and ends the program
#define RAIL_ASSERT(x, ...)                                                                                            \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(x))                                                                                                      \
        {                                                                                                              \
            ::Rail::Detail::Fail(::Rail::LogType::Validation, std::format(__VA_ARGS__));                               \
        }                                                                                                              \
    } while (0)
#endif

// your own messages
#define RAIL_LOG(...) ::Rail::Log(::Rail::LogType::Log, __VA_ARGS__)
#define RAIL_INFO(...) ::Rail::Log(::Rail::LogType::Info, __VA_ARGS__)
#define RAIL_WARN(...) ::Rail::Log(::Rail::LogType::Warn, __VA_ARGS__)
#define RAIL_FATAL(...) ::Rail::Log(::Rail::LogType::Fatal, __VA_ARGS__)
#define RAIL_VALIDATION(...) ::Rail::Log(::Rail::LogType::Validation, __VA_ARGS__)
#define RAIL_ERROR(...) ::Rail::Log(::Rail::LogType::Error, __VA_ARGS__)

// Rail's own messages, filtered by EnableRailLogs and the functions next to it
#define RAIL_INTERNAL_LOG(...) ::Rail::Detail::Log(::Rail::LogType::Log, ::Rail::LogSource::Rail, false, __VA_ARGS__)
#define RAIL_INTERNAL_INFO(...) ::Rail::Detail::Log(::Rail::LogType::Info, ::Rail::LogSource::Rail, false, __VA_ARGS__)
#define RAIL_INTERNAL_WARN(...) ::Rail::Detail::Log(::Rail::LogType::Warn, ::Rail::LogSource::Rail, false, __VA_ARGS__)
#define RAIL_INTERNAL_VALIDATION(...)                                                                                  \
    ::Rail::Detail::Log(::Rail::LogType::Validation, ::Rail::LogSource::Rail, false, __VA_ARGS__)
#define RAIL_INTERNAL_ERROR(...)                                                                                       \
    ::Rail::Detail::Log(::Rail::LogType::Error, ::Rail::LogSource::Rail, false, __VA_ARGS__)
#define RAIL_INTERNAL_FATAL(...)                                                                                       \
    ::Rail::Detail::Log(::Rail::LogType::Fatal, ::Rail::LogSource::Rail, false, __VA_ARGS__)
