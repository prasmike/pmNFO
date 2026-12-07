#pragma once

// Product identity shared by the version resource (pmNFO.rc) and the About window.
#define PMNFO_VERSION_MAJOR 1
#define PMNFO_VERSION_MINOR 0
#define PMNFO_VERSION_PATCH 65
#define PMNFO_VERSION_STRING "1.0.65"
#define PMNFO_PRODUCT_NAME "pmNFO"
#define PMNFO_DESCRIPTION "pmNFO | The Definitive NFO Viewer"
#define PMNFO_AUTHOR "prasmike"

// Wide form of a narrow string-literal macro for C++ (the L-prefixed expanded literal).
#define PMNFO_WIDE_IMPL(text) L##text
#define PMNFO_WIDE(text) PMNFO_WIDE_IMPL(text)
