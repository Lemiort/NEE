find_package(GTest REQUIRED)
include(GoogleTest)

function(nee_add_test target)
    add_executable(${target} ${ARGN})
    target_link_libraries(${target} PRIVATE nee::nee GTest::gtest_main)
    set_target_properties(${target} PROPERTIES
        CXX_STANDARD 23
        CXX_STANDARD_REQUIRED YES
        CXX_EXTENSIONS NO
    )
endfunction()

nee_add_test(math_migration_tests MathMigrationTests.cpp)
target_link_libraries(math_migration_tests PRIVATE glfw)
gtest_discover_tests(math_migration_tests)

nee_add_test(fixed_step_clock_tests FixedStepClockTests.cpp)
gtest_discover_tests(fixed_step_clock_tests)

nee_add_test(bounds_tests BoundsTests.cpp)
gtest_discover_tests(bounds_tests)

# These run from the project root: they load models by relative paths.
nee_add_test(model_loader_tests ModelLoaderTests.cpp)
gtest_discover_tests(model_loader_tests
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
)
nee_add_test(skeletal_animation_tests SkeletalAnimationTests.cpp)
gtest_discover_tests(skeletal_animation_tests
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
)
nee_add_test(mesh_lod_tests MeshLodTests.cpp)
gtest_discover_tests(mesh_lod_tests
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
)

nee_add_test(sky_tests SkyTests.cpp)
gtest_discover_tests(sky_tests)

nee_add_test(pbr_tests PbrTests.cpp)
gtest_discover_tests(pbr_tests)

# The pass header drags Camera and GBuffer in, so glfw links as in the
# other maths suites; no GL context: only the free functions run.
nee_add_test(screen_space_reflections_tests ScreenSpaceReflectionsTests.cpp)
target_link_libraries(screen_space_reflections_tests PRIVATE glfw)
gtest_discover_tests(screen_space_reflections_tests)

nee_add_test(render_settings_tests RenderSettingsTests.cpp)
target_link_libraries(render_settings_tests PRIVATE glfw)
gtest_discover_tests(render_settings_tests)

nee_add_test(shader_include_tests ShaderIncludeTests.cpp)
gtest_discover_tests(shader_include_tests)

nee_add_test(color_space_tests ColorSpaceTests.cpp)
gtest_discover_tests(color_space_tests)

nee_add_test(photometric_units_tests PhotometricUnitsTests.cpp)
gtest_discover_tests(photometric_units_tests)

nee_add_test(light_shadow_tests LightShadowTests.cpp)
gtest_discover_tests(light_shadow_tests)

# Pure CPU light gathering (no GL context; the glad header is declarations).
# Runs from the project root: the slot-cap test reads the real shader source.
nee_add_test(forward_light_gather_tests GatherForwardLightsTests.cpp)
gtest_discover_tests(forward_light_gather_tests
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
)

# Pure math (light shadow matrices); Camera is constructed without a context.
nee_add_test(light_shadow_matrix_tests LightShadowMatrixTests.cpp)
target_link_libraries(light_shadow_matrix_tests PRIVATE glfw)
gtest_discover_tests(light_shadow_matrix_tests)

# Exercises a real worker thread and wall-clock pacing; waits are bounded.
nee_add_test(simulation_thread_tests SimulationThreadTests.cpp)
gtest_discover_tests(simulation_thread_tests PROPERTIES TIMEOUT 60)

nee_add_test(async_asset_loader_tests AsyncAssetLoaderTests.cpp)
gtest_discover_tests(async_asset_loader_tests PROPERTIES TIMEOUT 60)

nee_add_test(material_texture_ownership_tests
    MaterialTextureOwnershipTests.cpp
    GpuResourceOwnershipTests.cpp
)
gtest_discover_tests(material_texture_ownership_tests
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
)

nee_add_test(opengl_render_tests OpenGLRenderTests.cpp)
target_compile_definitions(opengl_render_tests PRIVATE
    NEE_TEST_ASSET_ROOT="${PROJECT_SOURCE_DIR}"
    NEE_TEST_ARTIFACT_ROOT="${CMAKE_CURRENT_BINARY_DIR}/render-artifacts"
)
target_link_libraries(opengl_render_tests PRIVATE glfw stb::stb)
# Discovery only lists tests. GLFW is initialized inside each test, under Xvfb
# in CI. Run from the application build root, where runtime assets are copied.
gtest_discover_tests(opengl_render_tests
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
    PROPERTIES LABELS opengl TIMEOUT 60
)
