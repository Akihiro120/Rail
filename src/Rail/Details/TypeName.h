#pragma once
#include <string_view>

namespace Rail::Detail
{
    template <typename T>
    constexpr std::string_view TypeName()
    {
#if defined(__clang__) || defined(__GNUC__)
        std::string_view name = __PRETTY_FUNCTION__;
        std::string_view prefix = "T = ";
        std::size_t start = name.find(prefix) + prefix.size();
        std::size_t end = name.find_first_of(";]", start);
#elif defined(_MSC_VER)
        std::string_view name = __FUNCSIG__;
        std::size_t start = name.find("TypeName<") + 9;
        std::size_t end = name.rfind(">(void)");
#endif
        name = name.substr(start, end - start);
        for (std::string_view tag : {"class ", "struct "})
            if (name.starts_with(tag))
                name.remove_prefix(tag.size());
        return name;
    }
}
