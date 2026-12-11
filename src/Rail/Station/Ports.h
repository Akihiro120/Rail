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

#define RAIL_INPUT(name, ...)                                                                                          \
    Rail::Input<__VA_ARGS__> name                                                                                      \
    {                                                                                                                  \
        this                                                                                                           \
    }
#define RAIL_OUTPUT(name, ...)                                                                                         \
    Rail::Output<__VA_ARGS__> name                                                                                     \
    {                                                                                                                  \
        this                                                                                                           \
    }

#define RAIL_INOUT(name, ...)                                                                                          \
    Rail::InOut<__VA_ARGS__> name                                                                                      \
    {                                                                                                                  \
        this                                                                                                           \
    }
