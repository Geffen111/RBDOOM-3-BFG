include(../compileshaders.cmake)

file(GLOB globalshaders "BRDF.inc.hlsl" "global_inc.hlsl" "vulkan.hlsli" "renderParmSet0.inc.hlsl" "renderParmSet1.inc.hlsl" "renderParmSet2.inc.hlsl" "renderParmSet3.inc.hlsl" "renderParmSet4.inc.hlsl" "renderParmSet5.inc.hlsl" "renderParmSet6.inc.hlsl" "renderParmSet7.inc.hlsl" "renderParmSet8.inc.hlsl" "renderParmSet9.inc.hlsl" "renderParmSet10.inc.hlsl" "renderParmSet11.inc.hlsl" "renderParmSet12.inc.hlsl" "renderParmSet13.inc.hlsl" "renderParmSet14.inc.hlsl" "renderParmSet15.inc.hlsl" "renderParmSet16.inc.hlsl")
file(GLOB builtins "builtin/*.hlsl")
file(GLOB debug "builtin/debug/*hlsl")
file(GLOB fog "builtin/fog/*hlsl")
file(GLOB legacy "builtin/legacy/*hlsl")
file(GLOB lighting "builtin/lighting/*hlsl")
file(GLOB post "builtin/post/*hlsl")
file(GLOB ssao "builtin/SSAO/*hlsl")
file(GLOB ssgi "builtin/SSGI/*hlsl")
file(GLOB video "builtin/video/*hlsl")
file(GLOB vr "builtin/VR/*hlsl")
file(GLOB usershaders "*.hlsl")

list(REMOVE_ITEM usershaders ${globalshaders})

set(shaders ${globalshaders} ${builtins} ${debug} ${fog} ${legacy} ${lighting} ${post} ${ssao} ${ssgi} ${video} ${vr} ${usershaders})

source_group("builtin" FILES ${builtins})
source_group("builtin/debug" FILES ${debug})
source_group("builtin/fog" FILES ${fog})
source_group("builtin/legacy" FILES ${legacy})
source_group("builtin/lighting" FILES ${lighting})
source_group("builtin/post" FILES ${post})
source_group("builtin/SSAO" FILES ${ssao})
source_group("builtin/SSGI" FILES ${ssgi})
source_group("builtin/video" FILES ${video})
source_group("builtin/VR" FILES ${vr})
source_group("global" FILES ${globalshaders})

source_group("user" FILES ${usershaders})

if(STANDALONE)
    set(SHADER_OUTPUT_BASE ${CMAKE_CURRENT_SOURCE_DIR}/../../content/renderprogs2)
else()
    set(SHADER_OUTPUT_BASE ${CMAKE_CURRENT_SOURCE_DIR}/../../base/renderprogs2) # This path scheme is a bit odd.
endif()

compile_shaders_all_platforms(
    TARGET Shaders
    CONFIG ${CMAKE_CURRENT_SOURCE_DIR}/shaders.cfg
    OUTPUT_BASE ${SHADER_OUTPUT_BASE}
    SHADER_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}
    SOURCES ${shaders}
)

# fork: ray traced shadows use inline ray queries, which need shader model 6.5. They are a
# separate target so every other shader keeps the upstream shader model 6.0.
compile_shaders_all_platforms(
    TARGET ShadersRT
    CONFIG ${CMAKE_CURRENT_SOURCE_DIR}/shaders_rt.cfg
    OUTPUT_BASE ${SHADER_OUTPUT_BASE}
    SHADER_MODEL 6_5
    SHADER_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}
    SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/builtin/lighting/interactionRT.vs.hlsl ${CMAKE_CURRENT_SOURCE_DIR}/builtin/lighting/interactionRT.ps.hlsl
        ${CMAKE_CURRENT_SOURCE_DIR}/builtin/fog/volumetric_injectRT.cs.hlsl ${CMAKE_CURRENT_SOURCE_DIR}/builtin/fog/volumetric_inject.cs.hlsl
        ${CMAKE_CURRENT_SOURCE_DIR}/builtin/fog/volumetric_common.inc.hlsl
        ${CMAKE_CURRENT_SOURCE_DIR}/builtin/rt/reflections_trace.cs.hlsl ${CMAKE_CURRENT_SOURCE_DIR}/builtin/rt/reflections_light.cs.hlsl
        ${CMAKE_CURRENT_SOURCE_DIR}/builtin/rt/reflections_composite.cs.hlsl ${CMAKE_CURRENT_SOURCE_DIR}/builtin/rt/reflections_common.inc.hlsl
        ${CMAKE_CURRENT_SOURCE_DIR}/builtin/rt/rt_tables.inc.hlsl
        ${CMAKE_CURRENT_SOURCE_DIR}/builtin/rt/ao_trace.cs.hlsl ${CMAKE_CURRENT_SOURCE_DIR}/builtin/rt/ao_filter.cs.hlsl
        ${CMAKE_CURRENT_SOURCE_DIR}/builtin/rt/ao_common.inc.hlsl
        ${CMAKE_CURRENT_SOURCE_DIR}/builtin/rt/gi_copy.cs.hlsl ${CMAKE_CURRENT_SOURCE_DIR}/builtin/rt/gi_trace.cs.hlsl
        ${CMAKE_CURRENT_SOURCE_DIR}/builtin/rt/gi_light.cs.hlsl ${CMAKE_CURRENT_SOURCE_DIR}/builtin/rt/gi_integrate.cs.hlsl
        ${CMAKE_CURRENT_SOURCE_DIR}/builtin/rt/gi_common.inc.hlsl
        ${CMAKE_CURRENT_SOURCE_DIR}/builtin/rt/shadow_common.inc.hlsl ${CMAKE_CURRENT_SOURCE_DIR}/builtin/rt/shadow_temporal.cs.hlsl
        ${CMAKE_CURRENT_SOURCE_DIR}/builtin/rt/shadow_atrous.cs.hlsl
)
