include(FetchContent)
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG        3.4 # Pin to a specific release tag
    GIT_SHALLOW    TRUE
)

FetchContent_MakeAvailable(glfw)

rail_add_example(GLFW Main.cpp)
target_link_libraries(RailExample_GLFW PRIVATE glfw)
