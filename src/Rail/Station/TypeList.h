#pragma once
#include "Rail/Details/TypeName.h"
#include "Rail/Event/Event.h"
#include <string_view>
#include <typeindex>
#include <vector>

namespace Rail
{
    template <Concept::IsEvent... Ts>
    struct DepsList
    {
    };

    struct DeclaredType
    {
        std::string_view EventName;
        std::type_index TypeIndex;
    };

    template <typename T>
    concept DeclaresReads = requires { typename T::Reads; };

    template <typename T>
    concept DeclaresWrites = requires { typename T::Writes; };

    template <Concept::IsEvent... Ts>
    std::vector<DeclaredType> ToDeclaredList(DepsList<Ts...>)
    {
        return {DeclaredType{
            .EventName = Detail::TypeName<Ts>(),
            .TypeIndex = std::type_index(typeid(Ts)),
        }...};
    }
}
