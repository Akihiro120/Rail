#pragma once
#include "Id.h"
#include "Rail/Station/Station.h"
#include <concepts>
#include <type_traits>
#include <typeindex>

namespace Rail
{
    // what every resource station has, whatever it provides. the network uses it to deliver requests and run updates
    class ResourceStationBase : public Station
    {
        friend class Network;

        template <typename T>
        friend class Resources;

    public:
        // resource stations don't tick with the others; they change their resources in OnUpdate, between ticks
        void OnTick(TickContext tick) final
        {
        }

    protected:
        // runs after every tick, after this tick's requests were delivered, while no other Station runs. this is where
        // a resource station adds, replaces and frees its resources
        virtual void OnUpdate()
        {
        }

    private:
        virtual bool Accepts(std::type_index request) const = 0;
        virtual void Deliver(std::type_index request, void* data) = 0;
    };

    // a resource station for resources of type T, which the Resources<T> port looks up
    template <typename T>
    class ResourceProvider : public ResourceStationBase
    {
    public:
        using Resource = T;

        // the resource with this id, or nullptr. it's called from any Station, on any thread, during a tick, so it must
        // only read; nothing changes while a tick runs
        virtual const T* Find(Id id) const = 0;
    };

    template <typename T, typename... Requests>
    class ResourceStation;

    namespace Detail
    {
        // one OnRequest per request type a resource station takes
        template <typename Request>
        class RequestHandler
        {
        public:
            virtual ~RequestHandler() = default;

        protected:
            template <typename T, typename... Requests>
            friend class ::Rail::ResourceStation;

            virtual void OnRequest(Request&& request) = 0;
        };
    }

    // the base of a resource station: it owns every resource of type T, decides how they're stored and loaded, and
    // takes the request types listed after T, with one OnRequest for each
    template <typename T, typename... Requests>
    class ResourceStation : public ResourceProvider<T>, public Detail::RequestHandler<Requests>...
    {
        static_assert((std::is_class_v<Requests> && ...), "requests must be classes");
        static_assert((std::move_constructible<Requests> && ...), "requests must be movable");

    private:
        bool Accepts(std::type_index request) const final
        {
            return ((request == typeid(Requests)) || ... || false);
        }

        void Deliver(std::type_index request, void* data) final
        {
            ((request == typeid(Requests)
                  ? static_cast<Detail::RequestHandler<Requests>&>(*this).OnRequest(
                        std::move(*static_cast<Requests*>(data))
                    )
                  : void()),
             ...);
        }
    };
}
