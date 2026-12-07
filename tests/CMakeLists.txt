cmake_minimum_required(VERSION 3.10)

project(iio_genxml  C)
project(iio_info    C)
project(iio_attr    C)
project(iio_readdev C)
project(iio_reg     C)

if(APPLE)
	# Add relative rpath to iio library (which is in the same framework)
	set(CMAKE_INSTALL_RPATH "@executable_path/../..")
	set(CMAKE_BUILD_WITH_INSTALL_RPATH ON)
endif()

if (MSVC)
	include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../deps/wingetopt/src)
	set(GETOPT_C_FILE ${CMAKE_CURRENT_SOURCE_DIR}/../deps/wingetopt/src/getopt.c)
	set_source_files_properties(${GETOPT_C_FILE} PROPERTIES COMPILE_FLAGS -D_CRT_SECURE_NO_WARNINGS=1)
endif (MSVC)

if (WIN32)
	set(LIBIIO_ORIGINAL_FILENAME )
	set(LIBIIO_RC ${CMAKE_CURRENT_BINARY_DIR}/properties.rc)
	configure_file(../properties.rc.cmakein ${LIBIIO_RC} @ONLY)
endif()

if (CMAKE_COMPILER_IS_GNUCC)
	set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -DIIO_CHECK_RET")
endif()
add_library(iio_tests_helper STATIC iio_common.c gen_code.c)
target_link_libraries(iio_tests_helper iio)

add_executable(iio_genxml  iio_genxml.c   ${GETOPT_C_FILE} ${LIBIIO_RC})
add_executable(iio_info    iio_info.c     ${GETOPT_C_FILE} ${LIBIIO_RC})
add_executable(iio_attr    iio_attr.c     ${GETOPT_C_FILE} ${LIBIIO_RC})
add_executable(iio_readdev iio_readdev.c  ${GETOPT_C_FILE} ${LIBIIO_RC})
add_executable(iio_reg     iio_reg.c      ${GETOPT_C_FILE} ${LIBIIO_RC})
add_executable(iio_writedev iio_writedev.c  ${GETOPT_C_FILE} ${LIBIIO_RC})
add_executable(test_buffer_metadata_e2e test_buffer_metadata_e2e.c)
target_link_libraries(test_buffer_metadata_e2e iio)
add_executable(test_iiod_command_batch test_iiod_command_batch.c
	../iiod-command-batch.c)
target_include_directories(test_iiod_command_batch PRIVATE ..)
add_executable(test_metadata_batch_core test_metadata_batch_core.c)
target_include_directories(test_metadata_batch_core PRIVATE ..)
target_link_libraries(test_metadata_batch_core iio)
add_executable(test_buffer_block_lease test_buffer_block_lease.c)
target_include_directories(test_buffer_block_lease PRIVATE ..)
target_link_libraries(test_buffer_block_lease iio)
add_executable(test_direct_async_transport test_direct_async_transport.c
	../iiod-client.c ../iiod-command-batch.c ../lock.c ../utilities.c)
target_include_directories(test_direct_async_transport PRIVATE ..)
target_link_libraries(test_direct_async_transport iio)
if((PTHREAD_LIBRARIES OR ANDROID) AND NOT WIN32 AND NOT NO_THREADS)
	target_compile_definitions(test_metadata_batch_core PRIVATE
		METADATA_BATCH_TEST_PTHREAD=1)
	target_link_libraries(test_metadata_batch_core ${PTHREAD_LIBRARIES})
endif()

if (MSVC)
	target_link_options(iio_tests_helper PUBLIC /DEBUG)
	target_link_options(iio_genxml   PUBLIC /DEBUG)
	target_link_options(iio_info     PUBLIC /DEBUG)
	target_link_options(iio_attr     PUBLIC /DEBUG)
	target_link_options(iio_readdev  PUBLIC /DEBUG)
	target_link_options(iio_reg      PUBLIC /DEBUG)
	target_link_options(iio_writedev PUBLIC /DEBUG)
endif()

target_link_libraries(iio_genxml  iio iio_tests_helper)
target_link_libraries(iio_info    iio iio_tests_helper)
target_link_libraries(iio_attr    iio iio_tests_helper)
target_link_libraries(iio_readdev iio iio_tests_helper)
target_link_libraries(iio_reg     iio iio_tests_helper)
target_link_libraries(iio_writedev iio iio_tests_helper)

set(IIO_TESTS_TARGETS iio_genxml iio_info iio_attr iio_readdev iio_reg
	iio_writedev)

add_executable(test_direct_async_lifecycle test_direct_async_lifecycle.c)
target_include_directories(test_direct_async_lifecycle PRIVATE ../iiod)
list(APPEND IIO_TESTS_TARGETS test_direct_async_lifecycle)

add_executable(test_spf_scan_policy test_spf_scan_policy.c
	../iiod/spf-scan-policy.c)
target_include_directories(test_spf_scan_policy PRIVATE ../iiod)
list(APPEND IIO_TESTS_TARGETS test_spf_scan_policy)
add_executable(test_spf_visit_queue test_spf_visit_queue.c
	../iiod/spf-visit-queue.c)
target_include_directories(test_spf_visit_queue PRIVATE ../iiod)
list(APPEND IIO_TESTS_TARGETS test_spf_visit_queue)
add_executable(test_spf_scan_radio test_spf_scan_radio.c
	../iiod/spf-scan-radio.c)
target_include_directories(test_spf_scan_radio PRIVATE ../iiod)
list(APPEND IIO_TESTS_TARGETS test_spf_scan_radio)
add_executable(test_spf_visit_capacity test_spf_visit_capacity.c
	../iiod/spf-visit-queue.c)
target_include_directories(test_spf_visit_capacity PRIVATE ../iiod)
list(APPEND IIO_TESTS_TARGETS test_spf_visit_capacity)
add_executable(test_spf_scan_protocol test_spf_scan_protocol.c
	../iiod/spf-scan-protocol.c ../iiod/spf-scan-policy.c)
target_include_directories(test_spf_scan_protocol PRIVATE ../iiod)
list(APPEND IIO_TESTS_TARGETS test_spf_scan_protocol)
add_executable(test_spf_scan_session test_spf_scan_session.c
	../iiod/spf-scan-session.c ../iiod/spf-scan-protocol.c
	../iiod/spf-scan-policy.c ../iiod/spf-scan-radio.c
	../iiod/spf-visit-queue.c)
target_include_directories(test_spf_scan_session PRIVATE ../iiod)
list(APPEND IIO_TESTS_TARGETS test_spf_scan_session)
add_executable(test_spf_processed_rows test_spf_processed_rows.c ../iiod/spf-processed-rows.c)
target_include_directories(test_spf_processed_rows PRIVATE ../iiod)
list(APPEND IIO_TESTS_TARGETS test_spf_processed_rows)

add_executable(test_spf_processed_results test_spf_processed_results.c
	../iiod/spf-processed-results.c)
target_include_directories(test_spf_processed_results PRIVATE ../iiod)
list(APPEND IIO_TESTS_TARGETS test_spf_processed_results)
add_executable(test_spf_position_scan test_spf_position_scan.c
	../iiod/spf-scan-session.c ../iiod/spf-scan-protocol.c
	../iiod/spf-scan-policy.c ../iiod/spf-scan-radio.c
	../iiod/spf-visit-queue.c)
target_include_directories(test_spf_position_scan PRIVATE ../iiod)
list(APPEND IIO_TESTS_TARGETS test_spf_position_scan)
add_executable(test_spf_hop_protocol test_spf_hop_protocol.c
	../iiod/spf-hop-protocol.c)
add_executable(test_spf_hop_session test_spf_hop_session.c
	../iiod/spf-hop-protocol.c ../iiod/spf-hop-adaptive-protocol.c ../iiod/spf-hop-session.c)
add_executable(test_spf_hop_scheduler test_spf_hop_scheduler.c
	../iiod/spf-hop-protocol.c ../iiod/spf-hop-adaptive-protocol.c ../iiod/spf-hop-scheduler.c)
add_executable(test_spf_hop_adaptive test_spf_hop_adaptive.c
	../iiod/spf-hop-protocol.c ../iiod/spf-hop-adaptive-protocol.c
	../iiod/spf-hop-scheduler.c ../iiod/spf-hop-session.c)
target_include_directories(test_spf_hop_adaptive PRIVATE ../iiod)
target_link_libraries(test_spf_hop_adaptive ${PTHREAD_LIBRARIES})
target_include_directories(test_spf_hop_protocol PRIVATE ../iiod)
target_include_directories(test_spf_hop_session PRIVATE ../iiod)
target_include_directories(test_spf_hop_scheduler PRIVATE ../iiod)
target_link_libraries(test_spf_hop_scheduler ${PTHREAD_LIBRARIES})
list(APPEND IIO_TESTS_TARGETS test_spf_hop_protocol test_spf_hop_session test_spf_hop_scheduler
	test_spf_hop_adaptive)
if(IIOD_BUFFER_PERSISTENT_HOP_DEVICE_PROVIDER MATCHES
		"spf-hop-device-userspace\\.c$")
	add_executable(test_spf_hop_device_userspace
		test_spf_hop_device_userspace.c)
	if(IIOD_SCANNER_ADAPTIVE_HOP)
		target_compile_definitions(test_spf_hop_device_userspace PRIVATE IIOD_HAS_SCANNER_ADAPTIVE_HOP=1)
		target_sources(test_spf_hop_device_userspace PRIVATE
			../iiod/spf-hop-adaptive-protocol.c ../iiod/spf-hop-protocol.c)
	endif()
	target_include_directories(test_spf_hop_device_userspace PRIVATE ../iiod
		${IIOD_BUFFER_METADATA_INCLUDE_DIRS})
	target_link_libraries(test_spf_hop_device_userspace
		${PTHREAD_LIBRARIES})
	list(APPEND IIO_TESTS_TARGETS test_spf_hop_device_userspace)
endif()

if(IIOD_BUFFER_METADATA_PROVIDER MATCHES "spf-buffer-metadata\\.c$")
	set(SPF_RADIO_FRAME_V3_SOURCE "")
	set(SPF_THREAD_JOIN_SOURCE "")
	foreach(SPF_PROVIDER_SOURCE ${IIOD_BUFFER_METADATA_PROVIDER_EXTRA_SOURCES})
		if(SPF_PROVIDER_SOURCE MATCHES "spf_radio_frame_v3\\.c$")
			set(SPF_RADIO_FRAME_V3_SOURCE ${SPF_PROVIDER_SOURCE})
		endif()
		if(SPF_PROVIDER_SOURCE MATCHES "spf_thread_join\\.c$")
			set(SPF_THREAD_JOIN_SOURCE ${SPF_PROVIDER_SOURCE})
		endif()
	endforeach()
	if(NOT SPF_RADIO_FRAME_V3_SOURCE)
		message(FATAL_ERROR "SPF tandem tests require spf_radio_frame_v3.c")
	endif()
	if(NOT SPF_THREAD_JOIN_SOURCE)
		message(FATAL_ERROR "SPF temperature tests require spf_thread_join.c")
	endif()
	add_executable(test_spf_counter_metadata test_spf_counter_metadata.c
		../iiod/spf-counter-metadata.c ../iiod/spf-buffer-metadata.c
		../iiod/spf-buffer-layout.c ../iiod/spf-sampler-coverage.c
		../iiod/spf-temperature-cache.c ../iiod/spf-ddr-burst-request.c
		../iiod/spf-ddr-ring-request.c ../iiod/spf-scan-session.c
		../iiod/spf-scan-protocol.c ../iiod/spf-scan-policy.c
		../iiod/spf-scan-radio.c ../iiod/spf-visit-queue.c
		${IIOD_BUFFER_METADATA_PROVIDER_EXTRA_SOURCES})
	add_executable(test_spf_scan_time test_spf_scan_time.c ../iiod/spf-scan-radio.c)
	target_include_directories(test_spf_scan_time PRIVATE ../iiod ..
		${IIOD_BUFFER_METADATA_INCLUDE_DIRS})
	target_compile_options(test_spf_scan_time PRIVATE -ffunction-sections -fdata-sections)
	target_link_options(test_spf_scan_time PRIVATE -Wl,--gc-sections)
	target_link_libraries(test_spf_scan_time ${PTHREAD_LIBRARIES})
	target_include_directories(test_spf_counter_metadata PRIVATE ../iiod ..
		${IIOD_BUFFER_METADATA_INCLUDE_DIRS})
	target_link_libraries(test_spf_counter_metadata iio ${PTHREAD_LIBRARIES})
	target_link_options(test_spf_counter_metadata PRIVATE
		-Wl,--wrap=open -Wl,--wrap=close -Wl,--wrap=ioctl
		-Wl,--wrap=iio_device_get_name -Wl,--wrap=iio_buffer_start -Wl,--wrap=spf_tandem_session_acquire
		-Wl,--wrap=iio_device_reg_read
		-Wl,--wrap=spf_gain_sampler_start)
	add_executable(test_spf_tandem_session test_spf_tandem_session.c
		../iiod/spf-tandem-session.c)
	add_executable(test_spf_tandem_metadata test_spf_tandem_metadata.c
		../iiod/spf-tandem-metadata.c ${SPF_RADIO_FRAME_V3_SOURCE})
	add_executable(test_spf_temperature_cache test_spf_temperature_cache.c
		../iiod/spf-temperature-cache.c ${SPF_THREAD_JOIN_SOURCE})
	add_executable(test_spf_buffer_layout test_spf_buffer_layout.c
		../iiod/spf-buffer-layout.c)
	add_executable(test_spf_ddr_burst_request test_spf_ddr_burst_request.c
		../iiod/spf-ddr-burst-request.c)
	add_executable(test_spf_ddr_ring_request test_spf_ddr_ring_request.c
		../iiod/spf-ddr-ring-request.c)
	add_executable(test_spf_ddr_ring_status test_spf_ddr_ring_status.c
		../iiod/spf-ddr-ring-status.c)
	add_executable(test_spf_sampler_coverage test_spf_sampler_coverage.c
		../iiod/spf-sampler-coverage.c)
	add_executable(test_ddr_ring_core test_ddr_ring_core.c
		../iiod/ddr-ring-core.c)
	target_include_directories(test_spf_tandem_session PRIVATE ../iiod
		${IIOD_BUFFER_METADATA_INCLUDE_DIRS})
	if(IIOD_BUFFER_PERSISTENT_HOP_DEVICE_PROVIDER MATCHES
			"spf-hop-device-local\\.c$")
		target_compile_definitions(test_spf_tandem_session PRIVATE
			IIOD_HAS_KERNEL_PERSISTENT_HOP=1)
	endif()
	target_include_directories(test_spf_tandem_metadata PRIVATE ../iiod
		${IIOD_BUFFER_METADATA_INCLUDE_DIRS})
	target_include_directories(test_spf_temperature_cache PRIVATE ../iiod
		${IIOD_BUFFER_METADATA_INCLUDE_DIRS})
	target_include_directories(test_spf_buffer_layout PRIVATE ../iiod)
	target_include_directories(test_spf_ddr_burst_request PRIVATE ../iiod)
	target_include_directories(test_spf_ddr_ring_request PRIVATE ../iiod)
	target_include_directories(test_spf_ddr_ring_status PRIVATE ../iiod)
	target_include_directories(test_spf_sampler_coverage PRIVATE ../iiod)
	target_include_directories(test_ddr_ring_core PRIVATE ../iiod)
	target_link_libraries(test_spf_temperature_cache iio ${PTHREAD_LIBRARIES})
	set(IIO_TESTS_TARGETS ${IIO_TESTS_TARGETS}
		test_spf_tandem_session test_spf_tandem_metadata
		test_spf_temperature_cache test_spf_buffer_layout)
	list(APPEND IIO_TESTS_TARGETS test_spf_ddr_burst_request)
	list(APPEND IIO_TESTS_TARGETS test_spf_ddr_ring_request
		test_spf_ddr_ring_status test_spf_sampler_coverage test_ddr_ring_core)
endif()

if(PTHREAD_LIBRARIES OR ANDROID)
	project(iio_stresstest C)
	add_executable(iio_stresstest iio_stresstest.c)
	target_link_libraries(iio_stresstest iio iio_tests_helper ${PTHREAD_LIBRARIES})
	set(IIO_TESTS_TARGETS ${IIO_TESTS_TARGETS} iio_stresstest)

	target_link_libraries(iio_readdev  ${PTHREAD_LIBRARIES})
	target_link_libraries(iio_writedev ${PTHREAD_LIBRARIES})
endif()

if(${CMAKE_SYSTEM_NAME} MATCHES "Linux" AND
		(PTHREAD_LIBRARIES OR ANDROID) AND NOT NO_THREADS)
	add_executable(test_thread_pool_affinity test_thread_pool_affinity.c
		../iiod/thread-pool.c)
	target_include_directories(test_thread_pool_affinity PRIVATE ../iiod)
	target_compile_definitions(test_thread_pool_affinity PRIVATE _GNU_SOURCE=1)
	target_link_libraries(test_thread_pool_affinity ${PTHREAD_LIBRARIES})
	set_target_properties(test_thread_pool_affinity PROPERTIES
		C_STANDARD 99
		C_STANDARD_REQUIRED ON
		C_EXTENSIONS OFF)
endif()

set_target_properties(${IIO_TESTS_TARGETS} iio_tests_helper PROPERTIES
	C_STANDARD 99
	C_STANDARD_REQUIRED ON
	C_EXTENSIONS OFF
)
set_target_properties(test_iiod_command_batch test_metadata_batch_core
	test_buffer_block_lease test_direct_async_transport PROPERTIES
	C_STANDARD 99
	C_STANDARD_REQUIRED ON
	C_EXTENSIONS OFF
)

if(NOT SKIP_INSTALL_ALL)
	if(${CMAKE_SYSTEM_NAME} MATCHES "Darwin" AND OSX_FRAMEWORK)
		install(TARGETS ${IIO_TESTS_TARGETS} RUNTIME DESTINATION ${OSX_INSTALL_FRAMEWORKSDIR}/iio.framework/Tools)
	else()
		install(TARGETS ${IIO_TESTS_TARGETS} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
	endif()
endif()

# Make the test targets available to the main CMakeLists.txt
set(IIO_TESTS_TARGETS ${IIO_TESTS_TARGETS} PARENT_SCOPE)
