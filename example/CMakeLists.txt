# rail_add_example(<name> <sources>...)
# builds an example executable linked against Rail, the binary is named <name>
function(rail_add_example NAME)
    set (TARGET RailExample_${NAME})
    add_executable(${TARGET} ${ARGN})
    target_link_libraries(${TARGET} PRIVATE Rail::Rail)
    set_target_properties(${TARGET} PROPERTIES OUTPUT_NAME ${NAME})
endfunction()

# every subdirectory with a CMakeLists.txt is an example project
file(GLOB RAIL_EXAMPLE_DIRS LIST_DIRECTORIES true CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*)
foreach (DIR ${RAIL_EXAMPLE_DIRS})
    if (IS_DIRECTORY ${DIR} AND EXISTS ${DIR}/CMakeLists.txt)
        add_subdirectory(${DIR})
    endif()
endforeach()
