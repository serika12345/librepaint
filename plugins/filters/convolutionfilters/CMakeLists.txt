set(kritaconvolutionfilters_SOURCES
   convolutionfilters.cpp
   kis_convolution_filter.cpp )
kis_add_library(kritaconvolutionfilters MODULE ${kritaconvolutionfilters_SOURCES})
target_link_libraries(kritaconvolutionfilters kritaapplicationui)
install(TARGETS kritaconvolutionfilters  ${KRITA_PLUGIN_INSTALL_ARGS})
