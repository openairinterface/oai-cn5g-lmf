# SPDX-License-Identifier: LicenseRef-CSSL-1.0
add_library(LMF_ASSISTANCE STATIC lpp_assistance.cpp nrppa_assistance.cpp)
target_include_directories(LMF_ASSISTANCE PRIVATE ${SRC_TOP_DIR}/lpp ${SRC_TOP_DIR}/nrppa)
target_link_libraries(LMF_ASSISTANCE PUBLIC LPP NRPPA)
