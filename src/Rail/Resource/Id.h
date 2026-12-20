#pragma once
#include "Rail/Logging.h"
#include <compare>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <type_traits>

#ifndef NDEBUG
#include <mutex>
#include <unordered_map>
#endif

namespace Rail
{
#ifndef NDEBUG
    namespace Detail
    {
        // debug builds remember the name behind every Id made at runtime, so Ids can be printed, and two names with the
        // same hash are caught instead of silently sharing a resource
        struct IdNames
        {
            std::mutex Mutex;
            std::unordered_map<std::uint64_t, std::string> Names;
        };

        inline IdNames& GetIdNames()
        {
            static IdNames names;
            return names;
        }

        inline void RememberIdName(std::uint64_t value, std::string_view name)
        {
            IdNames& names = GetIdNames();
            std::lock_guard<std::mutex> lock(names.Mutex);

            auto [it, inserted] = names.Names.try_emplace(value, name);
            RAIL_ASSERT(
                inserted || it->second == name,
                "Rail::Id collision: '{}' and '{}' have the same hash; rename one of them",
                it->second,
                name
            );
        }

        // the remembered name, or empty. names are never removed, so the view stays valid
        inline std::string_view FindIdName(std::uint64_t value)
        {
            IdNames& names = GetIdNames();
            std::lock_guard<std::mutex> lock(names.Mutex);

            auto it = names.Names.find(value);
            return it == names.Names.end() ? std::string_view() : std::string_view(it->second);
        }
    }
#endif

    // names a resource of type T. it's a hash of the name, so every Station computes the same Id for the same name
    // without asking anyone, and lookups compare integers instead of strings. the type is part of the Id, so a texture's
    // Id can't be used to look up a mesh:
    //
    //   Rail::Id<Texture> rock("textures/rock.png");
    //
    // in debug builds an Id also knows its name, for printing: RAIL_WARN("missing {}", rock)
    template <typename T>
    struct Id
    {
        std::uint64_t Value = 0;

        constexpr Id() = default;

        constexpr explicit Id(std::string_view name) : Value(Hash(name))
        {
#ifndef NDEBUG
            if (std::is_constant_evaluated())
            {
                // made at compile time, from a literal, which lives as long as the program
                m_Name = name;
            }
            else
            {
                Detail::RememberIdName(Value, name);
            }
#endif
        }

        // the name it was made from, in debug builds; empty in release builds, and for Ids that were never named
        std::string_view Name() const
        {
#ifndef NDEBUG
            return m_Name.empty() ? Detail::FindIdName(Value) : m_Name;
#else
            return {};
#endif
        }

        // only the hash counts; the name is for printing
        constexpr bool operator==(const Id& other) const
        {
            return Value == other.Value;
        }

        constexpr auto operator<=>(const Id& other) const
        {
            return Value <=> other.Value;
        }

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

    private:
#ifndef NDEBUG
        std::string_view m_Name;
#endif
    };
}

// so an Id can be a key of std::unordered_map
template <typename T>
struct std::hash<Rail::Id<T>>
{
    std::size_t operator()(const Rail::Id<T>& id) const noexcept
    {
        return static_cast<std::size_t>(id.Value);
    }
};

// prints the name in debug builds, and the hash otherwise: "textures/rock.png" or "#1f3a9c0b5e7d2a46"
template <typename T>
struct std::formatter<Rail::Id<T>> : std::formatter<std::string_view>
{
    auto format(const Rail::Id<T>& id, std::format_context& context) const
    {
        std::string_view name = id.Name();
        if (!name.empty())
        {
            return std::formatter<std::string_view>::format(name, context);
        }

        return std::format_to(context.out(), "#{:016x}", id.Value);
    }
};
