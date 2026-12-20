#pragma once
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>

namespace Rail
{
    // names a resource. it's a hash of the name, so every Station computes the same Id for the same name without asking
    // anyone, and lookups compare integers instead of strings
    struct Id
    {
        std::uint64_t Value = 0;

        constexpr Id() = default;

        constexpr explicit Id(std::string_view name) : Value(Hash(name))
        {
        }

        constexpr auto operator<=>(const Id&) const = default;

        // FNV-1a
        static constexpr std::uint64_t Hash(std::string_view name)
        {
            std::uint64_t hash = 14695981039346656037ull;
            for (char c : name)
            {
                hash = (hash ^ static_cast<std::uint8_t>(c)) * 1099511628211ull;
            }
            return hash;
        }
    };
}

// so an Id can be a key of std::unordered_map
template <>
struct std::hash<Rail::Id>
{
    std::size_t operator()(const Rail::Id& id) const noexcept
    {
        return static_cast<std::size_t>(id.Value);
    }
};
