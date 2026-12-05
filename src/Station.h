#pragma once
#include "EventStore.h"
#include <concepts>
#include <memory>
#include <ranges>

namespace Rail
{
    template <typename Fn, typename Ret, typename... Args>
    concept Callable = std::invocable<Fn, Args...> && std::same_as<std::invoke_result_t<Fn, Args...>, Ret>;

    enum class Timing
    {
        Continue,
        Defer
    };

    class Station
    {
    public:
        // NOTE: should this declare dependencies?
        Station() = default;
        virtual ~Station() = default;

        // Runs immediately after being added to the Rail::Network
        virtual void OnAttach() = 0;

        // Runs once per tick, in line order
        virtual void OnTick() = 0;

    protected:
        // Event manipulation events
        template <EventType T> void Produce(T event, Timing queue = Timing::Continue)
        {
            Batch<T>& store = m_EventStore->GetOrCreate<T>();

            switch (queue)
            {
            case Rail::Timing::Continue:
                store.Add(std::move(event));
                break;
            case Rail::Timing::Defer:
                store.AddNext(std::move(event));
                break;
            }

            m_EventStore->StageBatch<T>();
        }

        template <std::ranges::input_range R>
            requires EventType<std::ranges::range_value_t<R>>
        void Produce(R&& range, Timing queue = Timing::Continue)
        {
            using T = std::ranges::range_value_t<R>;
            Batch<T>& store = m_EventStore->GetOrCreate<T>();

            for (auto&& event : range)
            {
                switch (queue)
                {
                case Rail::Timing::Continue:
                    store.Add(std::move(event));
                    break;
                case Rail::Timing::Defer:
                    store.AddNext(std::move(event));
                    break;
                }
            }

            m_EventStore->StageBatch<T>();
        }

        template <EventType T> std::ranges::view auto Events()
        {
            Batch<T>& batch = m_EventStore->GetOrCreate<T>();
            return batch.Events |
                   std::views::filter(
                       [](Slot<T>& e)
                       {
                           return !e.Handled;
                       }
                   ) |
                   std::views::transform(
                       [](Slot<T>& e)
                       {
                           return EventRef<T>(e);
                       }
                   );
        }

    private:
        friend class Network;
        std::shared_ptr<EventStore> m_EventStore;
    };

}

// concept
template <typename T>
concept StationType = std::derived_from<T, Rail::Station>;
