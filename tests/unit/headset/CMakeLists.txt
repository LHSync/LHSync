lhsync_add_test(NAME headset
  SOURCES blobs_test.cpp short_frame_test.cpp peers_test.cpp link_lines_test.cpp twin_cams_test.cpp csid_vc_test.cpp
          "${CMAKE_SOURCE_DIR}/headsets/common/peers.c" "${CMAKE_SOURCE_DIR}/headsets/common/link_lines.c")
