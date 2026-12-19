# Included by project(baseband_shared) so these per-source flags stay local
# to the M4 build, including on CMake 3.16. Each internal image carries its
# own copy of the linked service code. Keep the shared DSP kernels at -O3.
set_property(SOURCE
    baseband.cpp
    baseband_thread.cpp
    baseband_processor.cpp
    baseband_stats_collector.cpp
    event_m4.cpp
    rssi_thread.cpp
    stream_input.cpp
    stream_output.cpp
    debug.cpp
    ${COMMON}/buffer.cpp
    ${COMMON}/chibios_cpp.cpp
    ${COMMON}/event.cpp
    ${COMMON}/gcc.cpp
    ${COMMON}/message_queue.cpp
    ${COMMON}/performance_counter.cpp
    ${COMMON}/portapack_shared_memory.cpp
    ${COMMON}/random.cpp
    ${COMMON}/thread_wait.cpp
    ${COMMON}/utility.cpp
    APPEND PROPERTY COMPILE_OPTIONS -Os -falign-functions=2)

# The loader puts each external UI and its baseband in one 40 KiB bank.
# COMPILE_OPTIONS follows the per-mode COMPILE_FLAGS set by DeclareTargets.
set_property(SOURCE proc_gsm_rx.cpp gsm_l1_l2_l3.cpp proc_lte_rx.cpp lte_dsp.cpp
    APPEND PROPERTY COMPILE_OPTIONS -Os)
