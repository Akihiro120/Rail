#pragma once
#include "Event.h"
#include <concepts>
#include <cstdint>
#include <string_view>
#include <utility>

namespace Rail
{
    enum class TicketPriority
    {
        Low,
        Standard,
        Express
    };

    // this will act as a payload when used in Produce<T>() @ Station.
    // users can choose to copy data into it, or move data into it
    // NOTE: this can be used as an payload for the event, and metadata
    struct TicketMetadata
    {
        std::string_view Sender;
        std::uint64_t Tick = 0;
        TicketPriority Priority = TicketPriority::Standard;
    };

    template <typename T> struct Ticket
    {

        T Data;
        TicketMetadata Meta;
    };

    template <std::derived_from<Event> E>
    Ticket<E> CreateTicket(E event, TicketPriority priority = TicketPriority::Standard)
    {
        return Ticket<E>{
            .Data = std::move(event),
            .Meta = TicketMetadata{
                .Priority = priority,
            },
        };
    }
}
