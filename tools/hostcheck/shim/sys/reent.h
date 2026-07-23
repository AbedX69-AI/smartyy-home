#pragma once
/* host shim: complete dummy type so FreeRTOS StaticTask_t compiles */
struct _reent { int _dummy; };
