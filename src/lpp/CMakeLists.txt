set(LPP_DIR "${SRC_TOP_DIR}/lpp")
include_directories(${LPP_DIR})
file(GLOB LPP_src_files
    ${LPP_DIR}/*.c
    ${LPP_DIR}/*.cpp
)   

# Share the compatible asn1c runtime with NRPPa instead of resolving duplicate
# runtime symbols according to archive link order. ResponseTime is a distinct
# protocol type in LPP and must retain its own descriptor.
foreach(source ${LPP_src_files})
  get_filename_component(name ${source} NAME)
  if(EXISTS "${SRC_TOP_DIR}/nrppa/${name}" AND NOT name STREQUAL "ResponseTime.c")
    list(REMOVE_ITEM LPP_src_files ${source})
  endif()
endforeach()
add_library(LPP STATIC ${LPP_src_files})
target_compile_definitions(LPP PRIVATE
  asn_DEF_ResponseTime=asn_DEF_LPP_ResponseTime
  asn_MBR_ResponseTime_1=asn_MBR_LPP_ResponseTime_1
  asn_SPC_ResponseTime_specs_1=asn_SPC_LPP_ResponseTime_specs_1)
target_link_libraries(LPP PUBLIC NRPPA)
target_compile_definitions(LPP PUBLIC ASN_DISABLE_OER_SUPPORT)
#add_definitions("-DASN_EMIT_DEBUG=1")
#add_definitions("-DASN_THREAD_SAFE")
