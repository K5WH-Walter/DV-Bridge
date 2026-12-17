#pragma once

// DV-Bridge version. Bump here; the window title, the log banner and the
// executable's file properties all follow.
#define DVB_VERSION_MAJOR 1
#define DVB_VERSION_MINOR 2
#define DVB_VERSION_PATCH 0

#define DVB_STRINGIFY_(x) #x
#define DVB_STRINGIFY(x) DVB_STRINGIFY_(x)
#define DVB_WIDEN_(x) L##x
#define DVB_WIDEN(x) DVB_WIDEN_(x)

#define DVB_VERSION_STRING \
    DVB_STRINGIFY(DVB_VERSION_MAJOR) "." DVB_STRINGIFY(DVB_VERSION_MINOR) "." DVB_STRINGIFY(DVB_VERSION_PATCH)
#define DVB_VERSION_WSTRING DVB_WIDEN(DVB_VERSION_STRING)

#define DVB_CONTACT_URL "http://www.k5wh.net/zoom"
