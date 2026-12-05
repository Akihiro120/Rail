#pragma once
#include <Event.h>
#include <memory>
#include <span>
#include <typeindex>
#include <unordered_map>
#include <vector>

namespace Rail
{
    class Context
    {
    public:
        Context() = default;

        // template <std::derived_from<Event> T> std::span<const T> Read() const
        // {
        //     auto it = m_Events.find(typeid(T));
        //     if (it == m_Events.end())
        //     {
        //         return {};
        //     }
        //     return static_cast<const Batch<T>&>(*it->second).Events;
        // }

        template <typename T, typename... Args> void Produce(Args&&... args)
        {
            m_Events[typeid(T)].push_back(std::make_unique<T>(std::forward<Args>(args)...));
        }

    private:
        std::unordered_map<std::type_index, std::vector<std::unique_ptr<Event>>> m_Events;
    };
}
