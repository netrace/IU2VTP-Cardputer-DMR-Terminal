#pragma once
#include <cstdint>
typedef uint32_t EventBits_t;
typedef void* EventGroupHandle_t;
EventBits_t xEventGroupGetBits(EventGroupHandle_t);
