#pragma once
#include "Rail/Event/Event.h"
#include "Rail/Logging.h"
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace RailTest
{
    struct Ping : public Rail::Event
    {
        int x = 0;
    };

    struct Pong : public Rail::Event
    {
        int y = 0;
    };

    // an event that can only be moved
    struct MoveOnlyEvent : public Rail::Event
    {
        std::unique_ptr<int> value;
    };

    // an event that records how many times it was copied or moved
    struct CountingEvent : public Rail::Event
    {
        inline static int s_Copies = 0;
        inline static int s_Moves = 0;

        int value = 0;

        CountingEvent() = default;
        explicit CountingEvent(int v) : value(v)
        {
        }

        CountingEvent(const CountingEvent& other) : value(other.value)
        {
            ++s_Copies;
        }
        CountingEvent& operator=(const CountingEvent& other)
        {
            value = other.value;
            ++s_Copies;
            return *this;
        }

        CountingEvent(CountingEvent&& other) noexcept : value(other.value)
        {
            ++s_Moves;
        }
        CountingEvent& operator=(CountingEvent&& other) noexcept
        {
            value = other.value;
            ++s_Moves;
            return *this;
        }

        static void Reset()
        {
            s_Copies = 0;
            s_Moves = 0;
        }
    };

    struct LogEntry
    {
        Rail::LogType Type;
        std::string Message;
        Rail::LogSource Source = Rail::LogSource::App;
    };

    // captures every log message for the lifetime of the object
    class LogCapture
    {
    public:
        // every message is captured, Rail's own included, whatever the levels were
        LogCapture()
        {
            s_Entries.clear();
            Rail::SetLogLevel(Rail::LogType::Log);
            Rail::EnableAllRailLogs();
            Rail::Internal::SetLogCallback(
                [](const Rail::LogMessage& message)
                {
                    s_Entries.push_back(LogEntry{message.Type, std::string(message.Text), message.Source});
                }
            );
        }

        // puts the defaults back
        ~LogCapture()
        {
            Rail::Internal::SetLogCallback(nullptr);
            Rail::SetLogLevel(Rail::LogType::Log);
            Rail::ResetRailLogs();
        }

        LogCapture(const LogCapture&) = delete;
        LogCapture& operator=(const LogCapture&) = delete;

        const std::vector<LogEntry>& Entries() const
        {
            return s_Entries;
        }

        int Count(Rail::LogType type) const
        {
            int count = 0;
            for (const LogEntry& entry : s_Entries)
            {
                count += entry.Type == type;
            }
            return count;
        }

    private:
        inline static std::vector<LogEntry> s_Entries;
    };

    // a vector that stations can record into from several threads at once; push_back takes a lock.
    // read it once the ticks are done, so the reads need no lock
    template <typename T>
    class Recorder : public std::vector<T>
    {
    public:
        void push_back(T value)
        {
            std::lock_guard lock(m_Mutex);
            std::vector<T>::push_back(std::move(value));
        }

    private:
        std::mutex m_Mutex;
    };
}
