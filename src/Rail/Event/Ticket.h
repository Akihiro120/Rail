#pragma once
#include "Event.h"
#include <concepts>
#include <utility>

namespace Rail
{
    // this will act as a payload when used in Produce<T>() @ Station.
    // users can choose to copy data into it, or move data into it
    // NOTE: this can be used as an payload for the event, and metadata
    template <typename T> struct Ticket
    {
        T data;
    };

    template <std::derived_from<Event> E> Ticket<E> CreateTicket(E event)
    {
        return Ticket<E>{
            .data = std::move(event),
        };
    }
}
