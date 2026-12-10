#pragma once
#include <WebServer.h>

// K7 Controller Plus API routes (clouds, light-dose calibration, OTA updates).
// Called at the end of setupApiServer() so upstream routes stay untouched.
void setupPlusApi(WebServer& server);
