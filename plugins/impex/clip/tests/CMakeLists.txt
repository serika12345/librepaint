add_library(kritaclipwriter STATIC
    ../3rdparty/clipparse/clipwrite.cpp
    ../3rdparty/clipparse/clipencode.cpp
)
set_property(TARGET kritaclipwriter PROPERTY CXX_STANDARD 17)
target_link_libraries(kritaclipwriter PUBLIC kritaclip3rdparty)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(kritaclipwriter PRIVATE -w)
endif()

kis_add_test(
    KisClipImportContractTest.cpp
    TEST_NAME KisClipImportContractTest
    LINK_LIBRARIES kritaapplicationui kritatestsdk kritaclipcommon kritaclip3rdparty kritaclipwriter
    )
