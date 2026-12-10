#include <GLFW/glfw3.h>
#include <print>

#include <Rail.h>

struct PressedKeyEvent : public Rail::Event
{
    int Key = 0;
};

class GLFWStation : public Rail::Station
{
public:
    // using Writes = Rail::DepsList<PressedKeyEvent>;
    Rail::Output<PressedKeyEvent> m_KeyEvents{this};

    GLFWStation(int width, int height)
    {
        glfwInit();
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_RESIZABLE, false);

        m_Window = glfwCreateWindow(width, height, "GLFW Example", nullptr, nullptr);
        RAIL_ASSERT(m_Window, "Failed to create GLFW window");

        glfwSetWindowUserPointer(m_Window, this);
        glfwSetKeyCallback(
            m_Window,
            [](GLFWwindow* window, int key, int scan, int action, int mod)
            {
                GLFWStation* station = (GLFWStation*)glfwGetWindowUserPointer(window);
                if (station)
                {
                    if (action == GLFW_PRESS)
                    {
                        station->m_KeyEvents.Produce(
                            Rail::CreateTicket(
                                PressedKeyEvent{
                                    .Key = key,
                                }
                            )
                        );
                    }
                }
            }
        );
    }

    virtual void OnDetach() override
    {
        RAIL_LOG("Destroying GLFW");
        glfwDestroyWindow(m_Window);
        glfwTerminate();
    }

    virtual void OnTick(Rail::TickContext tick) override
    {
        glfwPollEvents();
    }

private:
    GLFWwindow* m_Window = nullptr;
};

class KeyReaderStation : public Rail::Station
{
public:
    // using Reads = Rail::DepsList<PressedKeyEvent>;
    // using Writes = Rail::DepsList<Rail::NetworkEvents::Exit>;

    Rail::Input<PressedKeyEvent> m_KeyEvents{this};
    Rail::Output<Rail::NetworkEvents::Exit> m_NetworkEvents{this};

    virtual void OnTick(Rail::TickContext tick) override
    {
        // listen for key pressed event
        for (Rail::EventRef<PressedKeyEvent> key : m_KeyEvents.Dispatch())
        {
            if (key->Key == GLFW_KEY_SPACE)
            {
                RAIL_LOG("Space has been pressed");
            }

            if (key->Key == GLFW_KEY_ESCAPE)
            {
                RAIL_LOG("Escape has been pressed, exiting!");
                m_NetworkEvents.Produce(Rail::CreateTicket(Rail::NetworkEvents::Exit()));
            }

            key.Handle();
        }
    }
};

int main()
{
    Rail::Network network;
    Rail::SetLogCallback(
        [](Rail::LogType, const char* msg)
        {
            std::print("[LOG]: {}\n", msg);
        }
    );

    network.CreateRailing(
        [](Rail::NetworkRailing& rail)
        {
            rail.AddStation<GLFWStation>(1920, 1080);
            rail.AddStation<KeyReaderStation>();
        }
    );

    double lastTime = glfwGetTime();
    while (network.IsRunning())
    {
        double now = glfwGetTime();
        network.Tick(now - lastTime);
        lastTime = now;
    }
}
