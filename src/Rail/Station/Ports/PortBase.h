#pragma once
#include <string_view>
#include <typeindex>
#include <unordered_map>

namespace Rail
{
    enum class PortAccess
    {
        Read,
        WriteShared,
        Modify,
        Write,
        WriteDefer,

        // resource access: no conflicts and no scheduling, see Resources<T>
        Resource,
    };

    using AccessMap = std::unordered_map<std::type_index, PortAccess>;

    class PortBase
    {
    public:
        PortAccess Access;
        std::type_index EventType;
        std::string_view EventName;

        PortBase(PortAccess acc, std::type_index type, std::string_view name)
            : Access(acc), EventType(type), EventName(name)
        {
        }
        virtual ~PortBase() = default;

        PortBase(const PortBase&) = delete;
        PortBase& operator=(const PortBase&) = delete;

        PortBase(PortBase&&) = delete;
        PortBase& operator=(PortBase&&) = delete;

        virtual void Bind()
        {
        }
    };
}
