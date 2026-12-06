cmake_minimum_required(VERSION 3.14)
project(mz2000_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
enable_testing()
set(MZ_SRC "${CMAKE_CURRENT_LIST_DIR}/../../src/mz2000")
add_library(mz_machine STATIC "${MZ_SRC}/Machine.cpp")
target_include_directories(mz_machine PUBLIC "${MZ_SRC}")
add_executable(machine_test machine_test.cpp)
target_link_libraries(machine_test PRIVATE mz_machine)
add_test(NAME machine COMMAND machine_test)

add_executable(tape_test tape_test.cpp)
target_link_libraries(tape_test PRIVATE mz_machine)
add_test(NAME tape COMMAND tape_test)

add_executable(input_test input_test.cpp)
target_include_directories(input_test PRIVATE "${MZ_SRC}/..")
target_link_libraries(input_test PRIVATE mz_machine)
add_test(NAME input COMMAND input_test)

add_executable(video_test video_test.cpp)
target_include_directories(video_test PRIVATE "${MZ_SRC}/..")
add_test(NAME video COMMAND video_test)

add_executable(packed_render_test packed_render_test.cpp)
target_link_libraries(packed_render_test PRIVATE mz_machine)
add_test(NAME packed_render COMMAND packed_render_test)

add_executable(tmds_test tmds_test.cpp)
target_include_directories(tmds_test PRIVATE "${MZ_SRC}/..")
add_test(NAME tmds COMMAND tmds_test)

add_executable(pit_test pit_test.cpp)
target_link_libraries(pit_test PRIVATE mz_machine)
add_test(NAME pit COMMAND pit_test)

add_executable(beeper_test beeper_test.cpp)
target_link_libraries(beeper_test PRIVATE mz_machine)
add_test(NAME beeper COMMAND beeper_test)

add_executable(events_test events_test.cpp)
target_link_libraries(events_test PRIVATE mz_machine)
add_test(NAME events COMMAND events_test)

add_executable(tape_browser_test tape_browser_test.cpp)
target_include_directories(tape_browser_test PRIVATE "${MZ_SRC}/..")
add_test(NAME tape_browser COMMAND tape_browser_test)

add_executable(tape_monitor_test tape_monitor_test.cpp)
target_link_libraries(tape_monitor_test PRIVATE mz_machine)
add_test(NAME tape_monitor COMMAND tape_monitor_test)

add_executable(multi_tape_test multi_tape_test.cpp)
target_link_libraries(multi_tape_test PRIVATE mz_machine)
add_test(NAME multi_tape COMMAND multi_tape_test)

add_executable(direct_tape_test direct_tape_test.cpp)
target_link_libraries(direct_tape_test PRIVATE mz_machine)
add_test(NAME direct_tape COMMAND direct_tape_test)

add_executable(tape_record_test tape_record_test.cpp)
target_link_libraries(tape_record_test PRIVATE mz_machine)
add_test(NAME tape_record COMMAND tape_record_test)

add_executable(apss_test apss_test.cpp)
target_link_libraries(apss_test PRIVATE mz_machine)
add_test(NAME apss COMMAND apss_test)

add_executable(fdc_test fdc_test.cpp)
target_link_libraries(fdc_test PRIVATE mz_machine)
add_test(NAME fdc COMMAND fdc_test)

add_executable(fdc_ipl_test fdc_ipl_test.cpp)
target_include_directories(fdc_ipl_test PRIVATE "${MZ_SRC}")
add_test(NAME fdc_ipl COMMAND fdc_ipl_test)

add_executable(fdc_drives_test fdc_drives_test.cpp)
target_include_directories(fdc_drives_test PRIVATE "${MZ_SRC}")
add_test(NAME fdc_drives COMMAND fdc_drives_test)

add_executable(fdc_dsk_test fdc_dsk_test.cpp)
target_include_directories(fdc_dsk_test PRIVATE "${MZ_SRC}")
add_test(NAME fdc_dsk COMMAND fdc_dsk_test)

add_executable(fdc_write_test fdc_write_test.cpp)
target_include_directories(fdc_write_test PRIVATE "${MZ_SRC}")
add_test(NAME fdc_write COMMAND fdc_write_test)

add_executable(new_disk_test new_disk_test.cpp)
target_include_directories(new_disk_test PRIVATE "${MZ_SRC}/..")
add_test(NAME new_disk COMMAND new_disk_test)

add_executable(fdc_format_test fdc_format_test.cpp)
target_include_directories(fdc_format_test PRIVATE "${MZ_SRC}")
add_test(NAME fdc_format COMMAND fdc_format_test)

add_executable(core_state_test core_state_test.cpp)
target_link_libraries(core_state_test PRIVATE mz_machine)
add_test(NAME core_state COMMAND core_state_test)

add_executable(tape_file_test tape_file_test.cpp)
target_link_libraries(tape_file_test PRIVATE mz_machine)
add_test(NAME tape_file COMMAND tape_file_test)

add_executable(cpu_state_codec_test cpu_state_codec_test.cpp)
target_include_directories(cpu_state_codec_test PRIVATE "${MZ_SRC}")
add_test(NAME cpu_state_codec COMMAND cpu_state_codec_test)

add_executable(tape_state_test tape_state_test.cpp)
target_include_directories(tape_state_test PRIVATE "${MZ_SRC}")
add_test(NAME tape_state COMMAND tape_state_test)

add_executable(fdc_state_test fdc_state_test.cpp)
target_include_directories(fdc_state_test PRIVATE "${MZ_SRC}")
add_test(NAME fdc_state COMMAND fdc_state_test)

add_executable(snapshot_state_test snapshot_state_test.cpp)
target_include_directories(snapshot_state_test PRIVATE "${MZ_SRC}")
add_test(NAME snapshot_state COMMAND snapshot_state_test)

add_executable(quick_state_test quick_state_test.cpp)
target_include_directories(quick_state_test PRIVATE "${MZ_SRC}/..")
add_test(NAME quick_state COMMAND quick_state_test)

option(MZ_CPU_TEST "Build Z80 integration test (selected backend)" OFF)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/MzZ80.cmake")
if(MZ_CPU_TEST)
    add_executable(cpu_test cpu_test.cpp)
    mz_add_z80(cpu_test "${MZ_SRC}")
    target_link_libraries(cpu_test PRIVATE mz_machine)
    add_test(NAME cpu COMMAND cpu_test)
endif()
