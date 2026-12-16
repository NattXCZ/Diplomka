set( LIB_NAME TLibStc )

set( STC_ROOT "${CMAKE_SOURCE_DIR}/../third_party/stc" )
set( STC_SRC  "${STC_ROOT}/ml_stc_src" )

set( SRC_FILES
  "${STC_SRC}/common.cpp"
  "${STC_SRC}/stc_embed_c.cpp"
  "${STC_SRC}/stc_extract_c.cpp"
  "${STC_SRC}/stc_ml_c.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/stc_hm_api.cpp"
)

set( INC_FILES
  "${STC_SRC}/common.h"
  "${STC_SRC}/stc_embed_c.h"
  "${STC_SRC}/stc_extract_c.h"
  "${STC_SRC}/stc_ml_c.h"
  "${STC_SRC}/sse_mathfun.h"
  "${CMAKE_CURRENT_SOURCE_DIR}/stc_hm_api.h"
)

add_library( ${LIB_NAME} STATIC ${SRC_FILES} ${INC_FILES} )

target_include_directories( ${LIB_NAME}
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
  PRIVATE
    ${STC_SRC}
    ${STC_ROOT}/include
)

if( MSVC )
  target_compile_options( ${LIB_NAME} PRIVATE /W0 /wd4996 /WX- )
else()
  target_compile_options( ${LIB_NAME} PRIVATE -w -msse2 -Wno-error )
endif()

set_target_properties( ${LIB_NAME} PROPERTIES FOLDER lib )
