rail_add_example(Stress Main.cpp)

# the many scenario templates go past MSVC's default limit of sections per object file
if (MSVC)
    target_compile_options(RailExample_Stress PRIVATE /bigobj)
endif()
