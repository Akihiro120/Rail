#include "Rail.h"
#include "TestHelpers.h"
#include <cstdio>
#include <cstdlib>
#include <gtest/gtest.h>
#include <initializer_list>
#include <ranges>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <typeindex>
#include <vector>

using namespace RailTest;

// stations live in a named namespace so their names in messages are predictable
namespace DeclTest
{
    struct Seen
    {
        inline static Recorder<int> Pings;
        inline static Recorder<int> Pongs;
        inline static Recorder<std::size_t> Counts;
        inline static Recorder<bool> HasEvents;

        static void Reset()
        {
            Pings.clear();
            Pongs.clear();
            Counts.clear();
            HasEvents.clear();
        }
    };

    class PingWriter : public Rail::Station
    {
    public:
        Rail::Write<Ping> m_PingOut{this};
    };

    class PongWriter : public Rail::Station
    {
    public:
        Rail::Write<Pong> m_PongOut{this};
    };

    class PingReader : public Rail::Station
    {
    public:
        Rail::Read<Ping> m_PingIn{this};
    };

    class PingPongReader : public Rail::Station
    {
    public:
        Rail::Read<Ping> m_PingIn{this};
        Rail::Read<Pong> m_PongIn{this};
    };

    class PingSelfLoop : public Rail::Station
    {
    public:
        Rail::Read<Ping> m_PingIn{this};
        Rail::Write<Ping> m_PingOut{this};
    };

    class PingDeferredWriter : public Rail::Station
    {
    public:
        Rail::WriteDefer<Ping> m_PingOut{this};
    };

    class PingModifier : public Rail::Station
    {
    public:
        Rail::Modify<Ping> m_PingIn{this};
    };

    // reads its own deferred pings, which it sees on the next tick
    class PingDeferredSelfLoop : public Rail::Station
    {
    public:
        Rail::Read<Ping> m_PingIn{this};
        Rail::WriteDefer<Ping> m_PingOut{this};
    };

    // two reading ports of the same type
    class PingReadAndModify : public Rail::Station
    {
    public:
        Rail::Read<Ping> m_PingView{this};
        Rail::Modify<Ping> m_PingIn{this};
    };

    // two writing ports of the same type
    class PingWriteAndDefer : public Rail::Station
    {
    public:
        Rail::Write<Ping> m_PingOut{this};
        Rail::WriteDefer<Ping> m_PingNext{this};
    };

    class ExitWriter : public Rail::Station
    {
    public:
        Rail::Write<Rail::NetworkEvents::Exit> m_ExitOut{this};
    };

    class ExitModifier : public Rail::Station
    {
    public:
        Rail::Modify<Rail::NetworkEvents::Exit> m_ExitIn{this};
    };

    class NoPorts : public Rail::Station
    {
    };

    class ThrowingPingWriter : public Rail::Station
    {
    public:
        Rail::Write<Ping> m_PingOut{this};

        ThrowingPingWriter()
        {
            throw std::runtime_error("constructor failed");
        }
    };

    // ---- stations that use their ports ----

    // produces Ping{1..3} and Pong{10} every tick, plus a deferred Ping{100}
    class Producer : public Rail::Station
    {
    public:
        Rail::Write<Ping> m_PingOut{this};
        Rail::WriteDefer<Ping> m_PingNext{this};
        Rail::Write<Pong> m_PongOut{this};

        void OnTick(Rail::TickContext) override
        {
            for (int i = 1; i <= 3; ++i)
            {
                m_PingOut.Emit(Ping{.x = i});
            }
            m_PongOut.Emit(Pong{.y = 10});
            m_PingNext.Emit(Ping{.x = 100});
        }
    };

    // reads both ports, keeping each type separate
    class SplitReader : public Rail::Station
    {
    public:
        Rail::Read<Ping> m_PingIn{this};
        Rail::Read<Pong> m_PongIn{this};

        void OnTick(Rail::TickContext) override
        {
            for (const Ping& ping : m_PingIn.Observe())
            {
                Seen::Pings.push_back(ping.x);
            }
            for (const Pong& pong : m_PongIn.Observe())
            {
                Seen::Pongs.push_back(pong.y);
            }
        }
    };

    // handles even pings through Dispatch
    class EvenHandler : public Rail::Station
    {
    public:
        Rail::Modify<Ping> m_PingIn{this};

        void OnTick(Rail::TickContext) override
        {
            for (auto ping : m_PingIn.Dispatch())
            {
                if (ping->x % 2 == 0)
                {
                    ping.Handle();
                }
            }
        }
    };

    // doubles every ping through Dispatch
    class Doubler : public Rail::Station
    {
    public:
        Rail::Modify<Ping> m_PingIn{this};

        void OnTick(Rail::TickContext) override
        {
            for (auto ping : m_PingIn.Dispatch())
            {
                ping.Mutable().x *= 2;
            }
        }
    };

    // records Size() and whether there are any pings
    class Counter : public Rail::Station
    {
    public:
        Rail::Read<Ping> m_PingIn{this};

        void OnTick(Rail::TickContext) override
        {
            Seen::Counts.push_back(m_PingIn.Size());
            Seen::HasEvents.push_back(!m_PingIn.Empty());
        }
    };

    // two inputs of the same type on one station
    class DoubleInput : public Rail::Station
    {
    public:
        Rail::Read<Ping> m_First{this};
        Rail::Read<Ping> m_Second{this};

        void OnTick(Rail::TickContext) override
        {
            for (const Ping& ping : m_First.Observe())
            {
                Seen::Pings.push_back(ping.x);
            }
            for (const Ping& ping : m_Second.Observe())
            {
                Seen::Pongs.push_back(ping.x);
            }
        }
    };

    // ---- stations that use ports too early ----

    class ProducesInConstructor : public Rail::Station
    {
    public:
        Rail::Write<Ping> m_PingOut{this};

        ProducesInConstructor()
        {
            m_PingOut.Emit(Ping{.x = 1});
        }
    };

    class DispatchesInConstructor : public Rail::Station
    {
    public:
        Rail::Modify<Ping> m_PingIn{this};

        DispatchesInConstructor()
        {
            for (auto ping : m_PingIn.Dispatch())
            {
                (void)ping;
            }
        }
    };

    class ObservesInConstructor : public Rail::Station
    {
    public:
        Rail::Read<Ping> m_PingIn{this};

        ObservesInConstructor()
        {
            for (const Ping& ping : m_PingIn.Observe())
            {
                (void)ping;
            }
        }
    };

    class CountsInConstructor : public Rail::Station
    {
    public:
        Rail::Read<Ping> m_PingIn{this};

        CountsInConstructor()
        {
            (void)m_PingIn.Size();
        }
    };
}

namespace
{
    template <typename T>
    concept ValidRead = requires { typename Rail::Read<T>; };

    template <typename T>
    concept ValidModify = requires { typename Rail::Modify<T>; };

    template <typename T>
    concept ValidWrite = requires { typename Rail::Write<T>; };

    template <typename T>
    concept ValidWriteDefer = requires { typename Rail::WriteDefer<T>; };

    template <typename T>
    concept ValidWriteShared = requires { typename Rail::WriteShared<T>; };

    // a read-only event, with and without a base class
    struct Camera
    {
        RAIL_READ_ONLY();
        int Frame = 0;
    };

    struct ReadOnlyPing : public Rail::Event
    {
        RAIL_READ_ONLY();
        int x = 0;
    };

    // an event with an unrelated type named ReadOnly is not read-only
    struct NotReadOnly
    {
        using ReadOnly = int;
    };

    template <typename Port, typename Event>
    concept CanProduce = requires(Port& port, Event event) { port.Emit(std::move(event)); };

    template <typename Port>
    concept CanDispatch = requires(Port& port) { port.Dispatch(); };

    template <typename Port>
    concept CanObserve = requires(Port& port) { port.Observe(); };

    class DeclarationTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            DeclTest::Seen::Reset();
        }

        template <typename... Stations> void Build()
        {
            (network.AddStation<Stations>(), ...);
        }

        // the railing is validated on the first tick after stations are added
        template <typename... Stations> void BuildAndValidate()
        {
            Build<Stations...>();
            network.Tick(0.0);
        }

        // number of messages of a type that contain all of the given text
        int CountContaining(Rail::LogType type, std::initializer_list<std::string> texts) const
        {
            int count = 0;
            for (const LogEntry& entry : logs.Entries())
            {
                bool matches = entry.Type == type;
                for (const std::string& text : texts)
                {
                    matches = matches && entry.Message.find(text) != std::string::npos;
                }
                count += matches;
            }
            return count;
        }

        int Warnings() const
        {
            return logs.Count(Rail::LogType::Warn);
        }

        // the info Validate gives for a write nothing reads
        int UnreadWrites() const
        {
            return CountContaining(Rail::LogType::Info, {"no other station reads it"});
        }

        // the info Validate gives for two stations writing the same type
        int SharedWrites() const
        {
            return CountContaining(Rail::LogType::Info, {"both write"});
        }

        int Validations() const
        {
            return logs.Count(Rail::LogType::Validation);
        }

        bool AnyValidationContains(const std::string& text) const
        {
            for (const LogEntry& entry : logs.Entries())
            {
                if (entry.Type == Rail::LogType::Validation && entry.Message.find(text) != std::string::npos)
                {
                    return true;
                }
            }
            return false;
        }

        LogCapture logs;
        Rail::Network network;
    };

    // adds a single station; used inside death tests
    template <typename T> void AddStationAlone()
    {
        // route log messages to stderr so the death test can match them
        Rail::Detail::SetLogCallback(
            [](Rail::LogType, const char* msg)
            {
                std::fprintf(stderr, "%s\n", msg);
            }
        );

        Rail::Network network;
        network.AddStation<T>();
    }
}

// ---- compile-time guarantees of the ports ----

TEST(Ports, OnlyEventsCanBePorted)
{
    static_assert(ValidRead<Ping> && ValidModify<Ping> && ValidWrite<Ping> && ValidWriteDefer<Ping>);
    static_assert(!ValidRead<int> && !ValidModify<int> && !ValidWrite<int> && !ValidWriteDefer<int>);
}

TEST(Ports, ReadOnlyEventsCanBeReadAndWrittenButNotModified)
{
    static_assert(Rail::Concept::IsReadOnlyEvent<Camera> && Rail::Concept::IsReadOnlyEvent<ReadOnlyPing>);
    static_assert(!Rail::Concept::IsReadOnlyEvent<Ping> && !Rail::Concept::IsReadOnlyEvent<NotReadOnly>);

    static_assert(ValidRead<Camera> && ValidWrite<Camera> && ValidWriteDefer<Camera> && ValidWriteShared<Camera>);
    static_assert(!ValidModify<Camera> && !ValidModify<ReadOnlyPing>);
    static_assert(ValidModify<Ping> && ValidModify<NotReadOnly>);

    // the marker doesn't stop the event being built with designated initializers
    Camera camera{.Frame = 3};
    EXPECT_EQ(camera.Frame, 3);
}

TEST(Ports, WritersOnlyEmitTheirOwnEventType)
{
    static_assert(CanProduce<Rail::Write<Ping>, Ping>);
    static_assert(CanProduce<Rail::WriteDefer<Ping>, Ping>);
    static_assert(!CanProduce<Rail::Write<Pong>, Ping>);
    static_assert(!CanProduce<Rail::WriteDefer<Pong>, Ping>);
}

TEST(Ports, ModifyHandsOutRefsAndReadHandsOutConstReferences)
{
    using DispatchRange = decltype(std::declval<Rail::Modify<Ping>&>().Dispatch());
    using ObserveRange = decltype(std::declval<const Rail::Read<Ping>&>().Observe());

    static_assert(std::ranges::view<DispatchRange>);
    static_assert(std::ranges::view<ObserveRange>);
    static_assert(std::is_same_v<std::ranges::range_value_t<DispatchRange>, Rail::EventRef<Ping>>);
    static_assert(std::is_same_v<std::ranges::range_reference_t<ObserveRange>, const Ping&>);
}

TEST(Ports, EachPortOnlyAllowsItsOwnAccess)
{
    // Read: observe only
    static_assert(CanObserve<Rail::Read<Ping>>);
    static_assert(!CanDispatch<Rail::Read<Ping>>);
    static_assert(!CanProduce<Rail::Read<Ping>, Ping>);

    // Modify: dispatch only
    static_assert(CanDispatch<Rail::Modify<Ping>>);
    static_assert(!CanProduce<Rail::Modify<Ping>, Ping>);

    // Write / WriteDefer: emit only
    static_assert(!CanDispatch<Rail::Write<Ping>> && !CanObserve<Rail::Write<Ping>>);
    static_assert(!CanDispatch<Rail::WriteDefer<Ping>> && !CanObserve<Rail::WriteDefer<Ping>>);
}

TEST(Ports, PortsDeclareTheirAccess)
{
    struct Probe : Rail::Station
    {
        Rail::Read<Ping> read{this};
        Rail::Modify<Ping> modify{this};
        Rail::Write<Ping> write{this};
        Rail::WriteDefer<Ping> writeDefer{this};
    } probe;

    EXPECT_EQ(probe.read.Access, Rail::PortAccess::Read);
    EXPECT_EQ(probe.modify.Access, Rail::PortAccess::Modify);
    EXPECT_EQ(probe.write.Access, Rail::PortAccess::Write);
    EXPECT_EQ(probe.writeDefer.Access, Rail::PortAccess::WriteDefer);
    EXPECT_EQ(probe.read.EventType, std::type_index(typeid(Ping)));
    EXPECT_EQ(probe.read.EventName, "RailTest::Ping");
}

// ---- runtime behaviour of the ports ----

TEST_F(DeclarationTest, InputSeesOnlyItsOwnEventType)
{
    Build<DeclTest::Producer, DeclTest::SplitReader>();
    network.Tick(0.0);

    EXPECT_EQ(DeclTest::Seen::Pings, (std::vector<int>{1, 2, 3}));
    EXPECT_EQ(DeclTest::Seen::Pongs, (std::vector<int>{10}));
}

TEST_F(DeclarationTest, OutputDeferredEventsArriveNextTick)
{
    Build<DeclTest::Producer, DeclTest::SplitReader>();
    network.Tick(0.0);
    network.Tick(0.0);

    EXPECT_EQ(DeclTest::Seen::Pings, (std::vector<int>{1, 2, 3, 100, 1, 2, 3}));
}

TEST_F(DeclarationTest, DispatchHandlesThroughThePort)
{
    Build<DeclTest::Producer, DeclTest::EvenHandler, DeclTest::SplitReader>();
    network.Tick(0.0);

    EXPECT_EQ(DeclTest::Seen::Pings, (std::vector<int>{1, 3}));
}

TEST_F(DeclarationTest, DispatchMutatesThroughThePort)
{
    Build<DeclTest::Producer, DeclTest::Doubler, DeclTest::SplitReader>();
    network.Tick(0.0);

    EXPECT_EQ(DeclTest::Seen::Pings, (std::vector<int>{2, 4, 6}));
}

TEST_F(DeclarationTest, CountAndHasEventsReflectUnhandledEvents)
{
    Build<DeclTest::Counter, DeclTest::Producer, DeclTest::EvenHandler>();

    // tick 0: Counter runs before anything is produced
    network.Tick(0.0);
    // tick 1: only the deferred Ping{100} is present when Counter runs
    network.Tick(0.0);

    EXPECT_EQ(DeclTest::Seen::Counts, (std::vector<std::size_t>{0, 1}));
    EXPECT_EQ(DeclTest::Seen::HasEvents, (std::vector<bool>{false, true}));
}

TEST_F(DeclarationTest, TwoInputsOfTheSameTypeSeeTheSameEvents)
{
    Build<DeclTest::Producer, DeclTest::DoubleInput>();
    network.Tick(0.0);

    EXPECT_EQ(DeclTest::Seen::Pings, (std::vector<int>{1, 2, 3}));
    EXPECT_EQ(DeclTest::Seen::Pongs, (std::vector<int>{1, 2, 3}));
}

// ---- railing validation from ports ----

TEST_F(DeclarationTest, ReadWithEarlierWriterPassesValidation)
{
    BuildAndValidate<DeclTest::PingWriter, DeclTest::PingReader>();
    EXPECT_EQ(Validations(), 0);
}

TEST_F(DeclarationTest, ReadWithoutAnyWriterFailsValidation)
{
    BuildAndValidate<DeclTest::PingReader>();

    EXPECT_EQ(Validations(), 1);
    EXPECT_TRUE(AnyValidationContains("DeclTest::PingReader"));
    EXPECT_TRUE(AnyValidationContains("RailTest::Ping"));
}

TEST_F(DeclarationTest, ReadBeforeAPlainWriterWarns)
{
    // valid, but the writer's events are cleared before the reader runs again, so the reader never sees them
    BuildAndValidate<DeclTest::PingReader, DeclTest::PingWriter>();

    EXPECT_EQ(Validations(), 0);
    EXPECT_EQ(Warnings(), 1);

    // the message names both stations and where they are, and how to fix it
    EXPECT_EQ(
        CountContaining(
            Rail::LogType::Warn,
            {"DeclTest::PingReader (#0)", "DeclTest::PingWriter (#1)", "RailTest::Ping", "RAIL_WRITE_DEFER"}
        ),
        1
    );
}

TEST_F(DeclarationTest, ModifyBeforeAPlainWriterWarns)
{
    BuildAndValidate<DeclTest::PingModifier, DeclTest::PingWriter>();

    EXPECT_EQ(Validations(), 0);
    EXPECT_EQ(CountContaining(Rail::LogType::Warn, {"DeclTest::PingModifier (#0)", "DeclTest::PingWriter (#1)"}), 1);
}

TEST_F(DeclarationTest, EachLaterWriterWarnsSeparately)
{
    BuildAndValidate<DeclTest::PingReader, DeclTest::PingWriter, DeclTest::PingWriter>();

    EXPECT_EQ(Warnings(), 2);
    EXPECT_EQ(CountContaining(Rail::LogType::Warn, {"(#1)"}), 1);
    EXPECT_EQ(CountContaining(Rail::LogType::Warn, {"(#2)"}), 1);
}

TEST_F(DeclarationTest, OnlyWritersAfterTheReaderWarn)
{
    // the first writer is fine; only the one added after the reader is reported
    BuildAndValidate<DeclTest::PingWriter, DeclTest::PingReader, DeclTest::PingWriter>();

    EXPECT_EQ(Validations(), 0);
    EXPECT_EQ(Warnings(), 1);
    EXPECT_EQ(CountContaining(Rail::LogType::Warn, {"DeclTest::PingReader (#1)", "(#2)"}), 1);
}

TEST_F(DeclarationTest, DeferredWriterAfterTheReaderIsFine)
{
    // deferred events reach every station next tick, so this is the intended way to send events backwards
    BuildAndValidate<DeclTest::PingReader, DeclTest::PingDeferredWriter>();

    EXPECT_EQ(Validations(), 0);
    EXPECT_EQ(Warnings(), 0);
}

TEST_F(DeclarationTest, DeferredWriterBeforeTheReaderIsFine)
{
    BuildAndValidate<DeclTest::PingDeferredWriter, DeclTest::PingReader>();

    EXPECT_EQ(Validations(), 0);
    EXPECT_EQ(Warnings(), 0);
}

TEST_F(DeclarationTest, ReadAndModifyOfTheSameTypeAreReportedOnce)
{
    // two reading ports of one type in one station give one message, not two
    BuildAndValidate<DeclTest::PingReadAndModify, DeclTest::PingWriter>();
    EXPECT_EQ(Warnings(), 1);
}

TEST_F(DeclarationTest, ReadAndModifyWithoutAWriterFailOnce)
{
    BuildAndValidate<DeclTest::PingReadAndModify>();
    EXPECT_EQ(Validations(), 1);
}

TEST_F(DeclarationTest, WriterOfADifferentEventDoesNotSatisfyRead)
{
    BuildAndValidate<DeclTest::PongWriter, DeclTest::PingReader>();
    EXPECT_EQ(Validations(), 1);
}

TEST_F(DeclarationTest, EachMissingReadIsReportedSeparately)
{
    BuildAndValidate<DeclTest::PingPongReader>();

    EXPECT_EQ(Validations(), 2);
    EXPECT_TRUE(AnyValidationContains("RailTest::Ping"));
    EXPECT_TRUE(AnyValidationContains("RailTest::Pong"));
}

TEST_F(DeclarationTest, OnlyTheMissingReadIsReported)
{
    BuildAndValidate<DeclTest::PingWriter, DeclTest::PingPongReader>();

    EXPECT_EQ(Validations(), 1);
    EXPECT_TRUE(AnyValidationContains("RailTest::Pong"));
}

TEST_F(DeclarationTest, WritesWithoutReadersPassValidation)
{
    BuildAndValidate<DeclTest::PingWriter, DeclTest::PongWriter>();
    EXPECT_EQ(Validations(), 0);
}

TEST_F(DeclarationTest, StationsWithoutPortsPassValidation)
{
    BuildAndValidate<DeclTest::NoPorts>();
    EXPECT_EQ(Validations(), 0);
}

TEST_F(DeclarationTest, StationReadingItsOwnWriteNeedsAnotherWriter)
{
    // a station's own events are committed after it runs and cleared before it runs again, so it never sees them
    BuildAndValidate<DeclTest::PingSelfLoop>();
    EXPECT_EQ(Validations(), 1);
}

TEST_F(DeclarationTest, StationReadingItsOwnDeferredWriteIsValid)
{
    // deferred events arrive next tick, so a station does see its own
    BuildAndValidate<DeclTest::PingDeferredSelfLoop>();

    EXPECT_EQ(Validations(), 0);
    EXPECT_EQ(Warnings(), 0);
}

TEST_F(DeclarationTest, DeferredWriterSatisfiesRead)
{
    BuildAndValidate<DeclTest::PingDeferredWriter, DeclTest::PingPongReader>();

    // only Pong is missing
    EXPECT_EQ(Validations(), 1);
    EXPECT_EQ(CountContaining(Rail::LogType::Validation, {"RailTest::Pong"}), 1);
}

// ---- writes nothing reads ----

TEST_F(DeclarationTest, WriteWithoutReadersIsReportedAsInfo)
{
    BuildAndValidate<DeclTest::PingWriter>();

    EXPECT_EQ(Validations(), 0);
    EXPECT_EQ(Warnings(), 0);
    EXPECT_EQ(CountContaining(Rail::LogType::Info, {"DeclTest::PingWriter (#0)", "RailTest::Ping"}), 1);
}

TEST_F(DeclarationTest, DeferredWriteWithoutReadersIsReportedAsInfo)
{
    BuildAndValidate<DeclTest::PingDeferredWriter>();
    EXPECT_EQ(UnreadWrites(), 1);
}

TEST_F(DeclarationTest, WriteWithAReaderIsNotReported)
{
    BuildAndValidate<DeclTest::PingWriter, DeclTest::PingReader>();
    EXPECT_EQ(UnreadWrites(), 0);
}

TEST_F(DeclarationTest, WriteReadByAnEarlierModifierIsNotReported)
{
    // the modifier still warns about the order, but the write does have a reader
    BuildAndValidate<DeclTest::PingModifier, DeclTest::PingWriter>();
    EXPECT_EQ(UnreadWrites(), 0);
}

TEST_F(DeclarationTest, WriteAndDeferOfTheSameTypeAreReportedOnce)
{
    BuildAndValidate<DeclTest::PingWriteAndDefer>();
    EXPECT_EQ(UnreadWrites(), 1);
}

TEST_F(DeclarationTest, ReadingYourOwnWriteDoesNotCountAsAReader)
{
    BuildAndValidate<DeclTest::PingDeferredSelfLoop>();
    EXPECT_EQ(UnreadWrites(), 1);
}

// ---- writes shared between stations ----

TEST_F(DeclarationTest, TwoWritersOfTheSameTypeAreReportedAsInfo)
{
    // writes always conflict, so the two stations can never run in parallel
    BuildAndValidate<DeclTest::PingWriter, DeclTest::PingWriter>();

    EXPECT_EQ(Validations(), 0);
    EXPECT_EQ(Warnings(), 0);
    EXPECT_EQ(
        CountContaining(
            Rail::LogType::Info, {"DeclTest::PingWriter (#0)", "DeclTest::PingWriter (#1)", "RailTest::Ping"}
        ),
        1
    );
}

TEST_F(DeclarationTest, DeferredAndPlainWritersOfTheSameTypeAreReported)
{
    BuildAndValidate<DeclTest::PingWriter, DeclTest::PingDeferredWriter>();
    EXPECT_EQ(SharedWrites(), 1);
}

TEST_F(DeclarationTest, EachPairOfWritersIsReportedOnce)
{
    BuildAndValidate<DeclTest::PingWriter, DeclTest::PingWriter, DeclTest::PingWriter>();

    EXPECT_EQ(SharedWrites(), 3);
    EXPECT_EQ(CountContaining(Rail::LogType::Info, {"(#0)", "(#1)", "both write"}), 1);
    EXPECT_EQ(CountContaining(Rail::LogType::Info, {"(#0)", "(#2)", "both write"}), 1);
    EXPECT_EQ(CountContaining(Rail::LogType::Info, {"(#1)", "(#2)", "both write"}), 1);
}

TEST_F(DeclarationTest, WriteAndDeferInOneStationIsNotReportedAsShared)
{
    BuildAndValidate<DeclTest::PingWriteAndDefer>();
    EXPECT_EQ(SharedWrites(), 0);
}

TEST_F(DeclarationTest, WritersOfDifferentTypesAreNotReportedAsShared)
{
    BuildAndValidate<DeclTest::PingWriter, DeclTest::PongWriter>();
    EXPECT_EQ(SharedWrites(), 0);
}

TEST_F(DeclarationTest, AWriterAndAReaderAreNotReportedAsShared)
{
    BuildAndValidate<DeclTest::PingWriter, DeclTest::PingReader, DeclTest::PingModifier>();
    EXPECT_EQ(SharedWrites(), 0);
}

// ---- exit events ----

TEST_F(DeclarationTest, ExitWriterIsNotReportedAsUnread)
{
    // the network reads exit events itself
    BuildAndValidate<DeclTest::ExitWriter>();

    EXPECT_EQ(UnreadWrites(), 0);
    EXPECT_EQ(Warnings(), 0);
}

TEST_F(DeclarationTest, ModifyingExitWarns)
{
    // handling an exit event would stop the network from exiting
    BuildAndValidate<DeclTest::ExitWriter, DeclTest::ExitModifier>();

    EXPECT_EQ(Validations(), 0);
    EXPECT_EQ(CountContaining(Rail::LogType::Warn, {"DeclTest::ExitModifier (#1)", "Rail::NetworkEvents::Exit"}), 1);
}

TEST_F(DeclarationTest, FailedStationDoesNotCountAsWriter)
{
    BuildAndValidate<DeclTest::ThrowingPingWriter, DeclTest::PingReader>();

    EXPECT_EQ(logs.Count(Rail::LogType::Error), 1);
    EXPECT_EQ(Validations(), 1);
}

TEST_F(DeclarationTest, WriterAddedBeforeAnEarlierRebuildSatisfiesRead)
{
    BuildAndValidate<DeclTest::PingWriter>();
    BuildAndValidate<DeclTest::PingReader>();

    EXPECT_EQ(Validations(), 0);
}

TEST_F(DeclarationTest, ValidationRunsOnTheFirstTick)
{
    network.AddStation<DeclTest::PingReader>();
    EXPECT_EQ(Validations(), 0);

    network.Tick(0.0);
    EXPECT_EQ(Validations(), 1);

    // and not again until another station is added
    network.Tick(0.0);
    EXPECT_EQ(Validations(), 1);
}

// ---- using a port before the station is attached ----

#if GTEST_HAS_DEATH_TEST && !defined(NDEBUG)

TEST(PortDeathTest, ProducingInConstructorExits)
{
    EXPECT_EXIT(
        AddStationAlone<DeclTest::ProducesInConstructor>(),
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "Produce called before OnAttach"
    );
}

TEST(PortDeathTest, DispatchingInConstructorExits)
{
    EXPECT_EXIT(
        AddStationAlone<DeclTest::DispatchesInConstructor>(),
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "Dispatch called before OnAttach"
    );
}

TEST(PortDeathTest, ObservingInConstructorExits)
{
    EXPECT_EXIT(
        AddStationAlone<DeclTest::ObservesInConstructor>(),
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "Observe called before OnAttach"
    );
}

TEST(PortDeathTest, CountingInConstructorExits)
{
    EXPECT_EXIT(
        AddStationAlone<DeclTest::CountsInConstructor>(),
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "Size called before OnAttach"
    );
}

#endif
