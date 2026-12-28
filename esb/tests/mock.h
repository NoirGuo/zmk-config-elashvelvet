#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <assert.h>
#define __packed __attribute__((packed))
#define BUILD_ASSERT(x,...) _Static_assert(x,#x)
#define __ASSERT_NO_MSG(x) assert(x)
#define ARRAY_SIZE(x) (sizeof(x)/sizeof(*(x)))
#define BIT(n) (1U<<(n))
#define MIN(a,b) ((a)<(b)?(a):(b))
#define MAX(a,b) ((a)>(b)?(a):(b))
#define CONFIG_ZMK_SPLIT_RELAY_EVENT 1
#define CONFIG_ZMK_SPLIT_RELAY_EVENT_TYPE_NAME_LEN 12
#define CONFIG_ZMK_SPLIT_RELAY_EVENT_DATA_LEN 24
typedef uint8_t zmk_hid_indicators_t;
struct zmk_sensor_channel_data { int32_t value[2]; };
static inline void sys_put_le16(uint16_t x,void *p){memcpy(p,&x,2);}
static inline void sys_put_le64(uint64_t x,void *p){memcpy(p,&x,8);}
static inline uint16_t sys_get_le16(const void *p){uint16_t x;memcpy(&x,p,2);return x;}
static inline uint64_t sys_get_le64(const void *p){uint64_t x;memcpy(&x,p,8);return x;}
#define USEC_PER_MSEC 1000U
