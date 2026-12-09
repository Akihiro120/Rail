#include <GLFW/glfw3.h>
#include <cstdlib>
#include <print>

#include <Rail.h>

struct PressedKeyEvent : public Rail::Event
{
    int Key = 0;
};

class GLFWStation : public Rail::Station
{
public:
    GLFWStation()
    {
        glfwInit();
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_RESIZABLE, false);

        m_Window = glfwCreateWindow(1280, 720, "GLFW Example", nullptr, nullptr);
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
                        station->Produce(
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

    ~GLFWStation()
    {
        glfwTerminate();
    }

    virtual void OnTick() override
    {
        glfwPollEvents();
    }

private:
    GLFWwindow* m_Window = nullptr;
};

class KeyReaderStation : public Rail::Station
{
public:
    virtual void OnTick() override
    {
        // listen for key pressed event
        for (const auto& key : Dispatch<PressedKeyEvent>())
        {
            if (key->Key == GLFW_KEY_SPACE)
            {
                RAIL_LOG("Space has been pressed");
            }
        }
    }
};

int main()
{
    Rail::Network network;
    network.SetLogCallback(
        [](Rail::LogType, const char* msg)
        {
            std::print("[LOG]: {}\n", msg);
        }
    );

    network.CreateRailing(
        [](Rail::NetworkRailing& rail)
        {
            rail.AddStation<GLFWStation>();
            rail.AddStation<KeyReaderStation>();
        }
    );

    while (network.IsRunning())
    {
        network.Tick();
    }
}
