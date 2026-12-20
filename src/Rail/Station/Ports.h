#pragma once
// #include "TypePools/InOut.h"
// #include "TypePools/Input.h"
// #include "TypePools/Output.h"
// Rail::Input<PressedKeyEvent> m_KeyEvents{this};
// Rail::Output<Rail::NetworkEvents::Exit> m_NetworkEvents{this};
// #include "Rail/Event/Event.h"
// #include "Rail/Event/EventBatch.h"
// #include "Rail/Station/Station.h"

// namespace Rail
// {
//     template <Concept::IsEvent T> class TypePool
//     {
//     protected:
//         Station* p_Station = nullptr;
//         EventBatch<T>* m_Batch = nullptr;
//     };
// }

#define RAIL_READ(name, ...)                                                                                           \
    Rail::Read<__VA_ARGS__> name                                                                                       \
    {                                                                                                                  \
        this                                                                                                           \
    }

#define RAIL_DATA(name, ...) Rail::Data<__VA_ARGS__> name

#define RAIL_WRITE(name, ...)                                                                                          \
    Rail::Write<__VA_ARGS__> name                                                                                      \
    {                                                                                                                  \
        this                                                                                                           \
    }

#define RAIL_WRITE_DEFER(name, ...)                                                                                    \
    Rail::WriteDefer<__VA_ARGS__> name                                                                                 \
    {                                                                                                                  \
        this                                                                                                           \
    }

#define RAIL_WRITE_SHARED(name, ...)                                                                                   \
    Rail::WriteShared<__VA_ARGS__> name                                                                                \
    {                                                                                                                  \
        this                                                                                                           \
    }

#define RAIL_RESOURCES(name, ...)                                                                                      \
    Rail::Resources<__VA_ARGS__> name                                                                                  \
    {                                                                                                                  \
        this                                                                                                           \
    }

#define RAIL_MODIFY(name, ...)                                                                                         \
    Rail::Modify<__VA_ARGS__> name                                                                                     \
    {                                                                                                                  \
        this                                                                                                           \
    }
