#include "Rail.h"
#include <string>

// ---- a resource, and the request that loads it ----

struct Texture
{
    int Width = 0;
};

struct LoadTexture
{
    std::string Path;
};

// owns every Texture; Rail's parts are Storage and Requests
class Textures : public Rail::ResourceStation<Texture>
{
public:
    Textures()
    {
        Requests.Handle(&Textures::Load);
    }

private:
    void Load(LoadTexture&& request)
    {
        RAIL_INFO("loading {}", request.Path);
        Storage.Set(Rail::Id<Texture>(request.Path), Texture{.Width = 64});
    }
};

// ---- an event, and two stations ----

struct Shot
{
    int Damage = 0;
};

class Player : public Rail::Station
{
    RAIL_WRITE(m_Shots, Shot);
    RAIL_RESOURCES(m_Textures, Texture);

    void OnTick(Rail::TickContext tick) override
    {
        if (tick.Number == 0)
        {
            m_Textures.Request(LoadTexture{"player.png"});
        }

        const Texture* sprite = m_Textures.Find(Rail::Id<Texture>("player.png"));
        RAIL_INFO("tick {}: {} sprite {}", tick.Number, Self.Name(), sprite ? "ready" : "not loaded yet");

        m_Shots.Emit({.Damage = 10});
    }
};

class Enemy : public Rail::Station
{
    RAIL_READ(m_Shots, Shot);
    int m_Health = 25;

    void OnTick(Rail::TickContext tick) override
    {
        for (const Shot& shot : m_Shots)
        {
            m_Health -= shot.Damage;
        }
        RAIL_INFO("tick {}: {} health {}", tick.Number, Self.Name(), m_Health);

        if (m_Health <= 0)
        {
            RAIL_INFO("{} is down, switching it off", Self.Name());
            Self.Deactivate();
        }
    }
};

int main()
{
    Rail::EnableConsoleLogging();

    Rail::Network network;
    network.AddStation<Textures>();
    network.AddStation<Player>();
    Enemy* enemy = network.AddStation<Enemy>();

    for (int i = 0; i < 4; ++i)
    {
        network.Tick(1.0 / 60.0);
    }

    RAIL_INFO("enemy still active: {}", enemy->Self.IsActive());
}
