#pragma once
#include <atomic>

namespace Rail
{
    struct Job
    {
        using JobFunc = void (*)(void*, std::size_t);

        JobFunc JobFunction = nullptr;
        std::atomic<std::size_t>* Counter = nullptr;
        void* Context = nullptr;
        std::size_t Index = 0;
    };
}
