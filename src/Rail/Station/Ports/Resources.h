#pragma once
#include "PortBase.h"
#include "Rail/Details/ParallelGuard.h"
#include "Rail/Details/TypeName.h"
#include "Rail/Event/EventBatch.h"
#include "Rail/Logging.h"
#include "Rail/Resource/Id.h"
#include "Rail/Resource/ResourceStation.h"
#include "Rail/Station/Station.h"
#include <algorithm>
#include <memory>
#include <string_view>
#include <type_traits>
#include <typeindex>
#include <utility>
#include <vector>

namespace Rail
{
    // what every Resources<T> port has, so the network can bind them to resource stations and collect their requests
    class ResourcePortBase : public PortBase, public IEventBatch
    {
        friend class Network;

    public:
        ResourcePortBase(Station* station, std::type_index type, std::string_view name)
            : PortBase(PortAccess::Resource, type, name), p_Station(station)
        {
            station->m_Ports.push_back(this);
        }

        ~ResourcePortBase() override
        {
            // the station rolls back its commit list when it is destroyed, after this port is already gone
            std::erase(p_Station->m_CommitList, static_cast<IEventBatch*>(this));
        }

        void Bind() override
        {
            // requests are staged here and committed with the station, like its events
            if (!std::ranges::contains(p_Station->m_CommitList, static_cast<IEventBatch*>(this)))
            {
                p_Station->m_CommitList.push_back(this);
            }
        }

        // whether a resource station provides this type
        bool IsProvided() const
        {
            return m_Provider != nullptr;
        }

        void Clear() override
        {
        }

        void Commit() override
        {
            for (auto& request : m_Staged)
            {
                m_Pending.push_back(std::move(request));
            }
            m_Staged.clear();
        }

        void Rollback() override
        {
            m_Staged.clear();
        }

    protected:
        struct RequestBase
        {
            virtual ~RequestBase() = default;
            virtual std::type_index Type() const = 0;
            virtual std::string_view Name() const = 0;
            virtual void* Data() = 0;
        };

        template <typename R>
        struct QueuedRequest : RequestBase
        {
            R Value;

            explicit QueuedRequest(R&& value) : Value(std::move(value))
            {
            }

            std::type_index Type() const override
            {
                return typeid(R);
            }

            std::string_view Name() const override
            {
                return Detail::TypeName<R>();
            }

            void* Data() override
            {
                return &Value;
            }
        };

        void Stage(std::unique_ptr<RequestBase> request)
        {
            m_Staged.push_back(std::move(request));
        }

        Station* p_Station = nullptr;
        ResourceStationBase* m_Provider = nullptr; // set by the network, only between ticks

    private:
        std::vector<std::unique_ptr<RequestBase>> m_Staged;  // this tick, until the station commits
        std::vector<std::unique_ptr<RequestBase>> m_Pending; // committed, delivered after the tick
    };

    // access to the resources of type T: look them up during any tick, from any thread, and send requests to the
    // resource station that provides them. it never makes a Station wait for another
    template <typename T>
    class Resources : public ResourcePortBase
    {
    public:
        Resources(Station* station) : ResourcePortBase(station, typeid(T), Detail::TypeName<T>())
        {
        }

        // the resource with this id, or nullptr if it doesn't exist or no resource station provides T. it doesn't
        // change during a tick; don't keep the pointer for a later one
        const T* Find(Id<T> id) const
        {
            if (m_Provider == nullptr)
            {
                return nullptr;
            }

            return static_cast<const ResourceStation<T>*>(m_Provider)->Find(id);
        }

        bool Contains(Id<T> id) const
        {
            return Find(id) != nullptr;
        }

        // queues a request for the resource station, delivered after this tick. requests from Stations added earlier
        // are delivered first, and each Station's in the order it made them
        template <typename R>
        void Request(R request)
        {
            using Type = R;

            RAIL_ASSERT(p_Station->m_EventStore, "Request called before OnAttach?");
            RAIL_ASSERT(!Detail::t_InParallelLoop, "Request called inside a parallel loop");
            RAIL_ASSERT(
                m_Provider == nullptr || m_Provider->Requests.Accepts(typeid(Type)),
                "{} has no request handler for {}; add one with AddRequestHandler",
                m_Provider->Self.Name(),
                Detail::TypeName<Type>()
            );

            Stage(std::make_unique<QueuedRequest<Type>>(std::move(request)));
        }
    };
}
