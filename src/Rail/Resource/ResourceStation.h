#pragma once
#include "Id.h"
#include "Rail/Details/TypeName.h"
#include "Rail/Logging.h"
#include "Rail/Station/Station.h"
#include <concepts>
#include <functional>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <utility>

namespace Rail
{
    namespace Detail
    {
        // the request type a handler takes, read from its one parameter; it has no Type for generic lambdas
        template <typename Fn>
        struct RequestOf
        {
        };

        template <typename Fn>
            requires requires { &Fn::operator(); }
        struct RequestOf<Fn> : RequestOf<decltype(&Fn::operator())>
        {
        };

        template <typename Class, typename Return, typename Arg>
        struct RequestOf<Return (Class::*)(Arg) const>
        {
            using Type = std::remove_cvref_t<Arg>;
        };

        template <typename Class, typename Return, typename Arg>
        struct RequestOf<Return (Class::*)(Arg)>
        {
            using Type = std::remove_cvref_t<Arg>;
        };

        template <typename Return, typename Arg>
        struct RequestOf<Return (*)(Arg)>
        {
            using Type = std::remove_cvref_t<Arg>;
        };

        // the class a member function belongs to
        template <typename Fn>
        struct MemberClass
        {
        };

        template <typename Class, typename Return, typename Arg>
        struct MemberClass<Return (Class::*)(Arg)>
        {
            using Type = Class;
        };

        template <typename Class, typename Return, typename Arg>
        struct MemberClass<Return (Class::*)(Arg) const>
        {
            using Type = const Class;
        };
    }

    // the requests a resource station takes, and the function that handles each. a resource station reaches it as
    // Requests:
    //
    //   Requests.Handle(&Textures::Load);
    //   Requests.Handle([this](const UnloadTexture& request) { ... });
    //
    // a handler is one of the station's member functions or any callable, taking the request by value, by const
    // reference or by rvalue reference. it runs after the tick the request was sent in, once per request. handlers are
    // opt in: a resource station without any takes no requests
    class RequestHandlers
    {
        friend class Network;

        template <typename T>
        friend class Resources;

    public:
        explicit RequestHandlers(Station* owner) : m_Owner(owner)
        {
        }

        // it belongs to its station, so it can't be copied away from it
        RequestHandlers(const RequestHandlers&) = delete;
        RequestHandlers& operator=(const RequestHandlers&) = delete;

        // handles requests of the handler's parameter type. call it from the constructor or OnAttach
        template <typename Fn>
            requires requires { typename Detail::RequestOf<std::decay_t<Fn>>::Type; }
        void Handle(Fn&& handler)
        {
            Handle<typename Detail::RequestOf<std::decay_t<Fn>>::Type>(std::forward<Fn>(handler));
        }

        // the same, with the request type written out, which generic lambdas need
        template <typename Request, typename Fn>
        void Handle(Fn&& handler)
        {
            static_assert(std::is_class_v<Request> && std::move_constructible<Request>, "requests must be movable");
            RAIL_ASSERT(
                !m_Handlers.contains(typeid(Request)),
                "this resource station already has a request handler for {}",
                Detail::TypeName<Request>()
            );

            if constexpr (std::is_member_function_pointer_v<std::decay_t<Fn>>)
            {
                using Class = typename Detail::MemberClass<std::decay_t<Fn>>::Type;
                Station* owner = m_Owner;
                m_Handlers[typeid(Request)] = [owner, handler](void* data)
                {
                    (static_cast<Class*>(owner)->*handler)(std::move(*static_cast<Request*>(data)));
                };
            }
            else
            {
                m_Handlers[typeid(Request)] = [handler = std::forward<Fn>(handler)](void* data) mutable
                {
                    handler(std::move(*static_cast<Request*>(data)));
                };
            }
        }

        // whether it handles requests of this type
        template <typename Request>
        bool Handles() const
        {
            return Accepts(typeid(Request));
        }

    private:
        bool Accepts(std::type_index request) const
        {
            return m_Handlers.contains(request);
        }

        void Deliver(std::type_index request, void* data)
        {
            m_Handlers.at(request)(data);
        }

        Station* m_Owner;
        std::unordered_map<std::type_index, std::function<void(void*)>> m_Handlers;
    };

    // the built-in storage of a resource station: resources by id. a resource station reaches it as Storage, and changes
    // it only between ticks: in OnAttach, in request handlers, in OnAfterTick or in OnDetach
    template <typename T>
    class ResourceStorage
    {
    public:
        ResourceStorage() = default;

        // it belongs to its station, so it can't be copied away from it
        ResourceStorage(const ResourceStorage&) = delete;
        ResourceStorage& operator=(const ResourceStorage&) = delete;

        // adds the resource, or replaces the one with this id
        T& Set(Id<T> id, T resource)
        {
            return m_Resources.insert_or_assign(id, std::move(resource)).first->second;
        }

        // removes it; returns whether it was there
        bool Remove(Id<T> id)
        {
            return m_Resources.erase(id) > 0;
        }

        // the resource, to change it, or nullptr
        T* Get(Id<T> id)
        {
            auto it = m_Resources.find(id);
            return it == m_Resources.end() ? nullptr : &it->second;
        }

        // the resource, to read it, or nullptr
        const T* Find(Id<T> id) const
        {
            auto it = m_Resources.find(id);
            return it == m_Resources.end() ? nullptr : &it->second;
        }

        bool Contains(Id<T> id) const
        {
            return m_Resources.contains(id);
        }

        std::size_t Size() const
        {
            return m_Resources.size();
        }

        bool Empty() const
        {
            return m_Resources.empty();
        }

        // every resource, by id
        const std::unordered_map<Id<T>, T>& All() const
        {
            return m_Resources;
        }

    private:
        std::unordered_map<Id<T>, T> m_Resources;
    };

    // what every resource station has, whatever it provides. the network uses it to deliver requests and run
    // OnAfterTick
    class ResourceStationBase : public Station
    {
        friend class Network;

        template <typename T>
        friend class Resources;

    public:
        // resource stations don't tick with the other Stations; their resources only change between ticks
        void OnTick(TickContext tick) final
        {
        }

    protected:
        // Rail's built-in request handling: Requests.Handle(&MyStation::Load). opt in; without handlers a resource
        // station takes no requests
        RequestHandlers Requests{this};

        // optional: runs after every tick, once that tick's requests have been handled, while no other Station runs.
        // this is the place to finish loads, free resources nobody needs and change anything else
        virtual void OnAfterTick()
        {
        }
    };

    // a Station that owns every resource of type T. other Stations look its resources up and send it requests through
    // a Resources<T> port; the resources only change between ticks, so they never make one Station wait for another.
    // only one resource station can provide each type
    //
    // it keeps its resources in Rail's built-in Storage, or anywhere else by overriding Find
    template <typename T>
    class ResourceStation : public ResourceStationBase
    {
    public:
        using Resource = T;

        // how other Stations look a resource up. it's called from any thread during a tick, so it must only read. by
        // default it looks in Storage; override it to keep resources your own way
        virtual const T* Find(Id<T> id) const
        {
            return Storage.Find(id);
        }

    protected:
        // Rail's built-in storage: Storage.Set(id, resource), Storage.Remove(id), Storage.Get(id), Storage.All()
        ResourceStorage<T> Storage;
    };
}
