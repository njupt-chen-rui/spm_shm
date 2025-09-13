/**
 * @file xp_serialization.h
 * @brief Cross-platform shared memory serialization interface
 */

#ifndef XP_SERIALIZATION_H
#define XP_SERIALIZATION_H

#include "xplatform_shm.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* 数据类型枚举 */
typedef enum {
    XP_DT_NULL = 0,
    XP_DT_BOOL,
    XP_DT_INT8,
    XP_DT_INT16,
    XP_DT_INT32,
    XP_DT_INT64,
    XP_DT_UINT8,
    XP_DT_UINT16,
    XP_DT_UINT32,
    XP_DT_UINT64,
    XP_DT_FLOAT,
    XP_DT_DOUBLE,
    XP_DT_STRING,
    XP_DT_BINARY,
    XP_DT_ARRAY,
    XP_DT_OBJECT,
    XP_DT_MAP
} xp_data_type_t;

/* 序列化头部 */
typedef struct {
    uint32_t magic;           /* 魔数 */
    uint32_t version;         /* 版本号 */
    uint32_t flags;           /* 标志位 */
    uint32_t checksum;        /* 校验和 */
    uint64_t timestamp;       /* 时间戳 */
    uint32_t data_size;       /* 数据大小 */
    uint32_t header_size;     /* 头部大小 */
    xp_data_type_t root_type; /* 根数据类型 */
} xp_serialized_header_t;

/* 序列化器接口 */
typedef struct xp_serializer xp_serializer_t;

/* 创建序列化器 */
xp_error_t xp_serializer_create(xp_serializer_t** serializer, uint32_t flags);

/* 销毁序列化器 */
void xp_serializer_destroy(xp_serializer_t* serializer);

/* 序列化基本类型 */
xp_error_t xp_serialize_bool(xp_serializer_t* serializer, bool value);
xp_error_t xp_serialize_int8(xp_serializer_t* serializer, int8_t value);
xp_error_t xp_serialize_int16(xp_serializer_t* serializer, int16_t value);
xp_error_t xp_serialize_int32(xp_serializer_t* serializer, int32_t value);
xp_error_t xp_serialize_int64(xp_serializer_t* serializer, int64_t value);
xp_error_t xp_serialize_uint8(xp_serializer_t* serializer, uint8_t value);
xp_error_t xp_serialize_uint16(xp_serializer_t* serializer, uint16_t value);
xp_error_t xp_serialize_uint32(xp_serializer_t* serializer, uint32_t value);
xp_error_t xp_serialize_uint64(xp_serializer_t* serializer, uint64_t value);
xp_error_t xp_serialize_float(xp_serializer_t* serializer, float value);
xp_error_t xp_serialize_double(xp_serializer_t* serializer, double value);
xp_error_t xp_serialize_string(xp_serializer_t* serializer, const char* value);
xp_error_t xp_serialize_binary(xp_serializer_t* serializer, const void* data, size_t size);

/* 序列化复杂数据结构 */
xp_error_t xp_serialize_array_begin(xp_serializer_t* serializer, uint32_t size);
xp_error_t xp_serialize_array_end(xp_serializer_t* serializer);

xp_error_t xp_serialize_object_begin(xp_serializer_t* serializer, const char* type);
xp_error_t xp_serialize_object_field(xp_serializer_t* serializer, const char* name, xp_data_type_t type);
xp_error_t xp_serialize_object_end(xp_serializer_t* serializer);

xp_error_t xp_serialize_map_begin(xp_serializer_t* serializer, uint32_t size);
xp_error_t xp_serialize_map_end(xp_serializer_t* serializer);

/* 获取序列化结果 */
xp_error_t xp_serializer_get_data(xp_serializer_t* serializer, void** data, size_t* size);

/* 重置序列化器 */
xp_error_t xp_serializer_reset(xp_serializer_t* serializer);

/* 反序列化器接口 */
typedef struct xp_deserializer xp_deserializer_t;

/* 创建反序列化器 */
xp_error_t xp_deserializer_create(xp_deserializer_t** deserializer, const void* data, size_t size);

/* 销毁反序列化器 */
void xp_deserializer_destroy(xp_deserializer_t* deserializer);

/* 反序列化基本类型 */
xp_error_t xp_deserialize_bool(xp_deserializer_t* deserializer, bool* value);
xp_error_t xp_deserialize_int8(xp_deserializer_t* deserializer, int8_t* value);
xp_error_t xp_deserialize_int16(xp_deserializer_t* deserializer, int16_t* value);
xp_error_t xp_deserialize_int32(xp_deserializer_t* deserializer, int32_t* value);
xp_error_t xp_deserialize_int64(xp_deserializer_t* deserializer, int64_t* value);
xp_error_t xp_deserialize_uint8(xp_deserializer_t* deserializer, uint8_t* value);
xp_error_t xp_deserialize_uint16(xp_deserializer_t* deserializer, uint16_t* value);
xp_error_t xp_deserialize_uint32(xp_deserializer_t* deserializer, uint32_t* value);
xp_error_t xp_deserialize_uint64(xp_deserializer_t* deserializer, uint64_t* value);
xp_error_t xp_deserialize_float(xp_deserializer_t* deserializer, float* value);
xp_error_t xp_deserialize_double(xp_deserializer_t* deserializer, double* value);
xp_error_t xp_deserialize_string(xp_deserializer_t* deserializer, char** value);
xp_error_t xp_deserialize_binary(xp_deserializer_t* deserializer, void** data, size_t* size);

/* 反序列化复杂数据结构 */
xp_error_t xp_deserialize_array_begin(xp_deserializer_t* deserializer, uint32_t* size);
xp_error_t xp_deserialize_array_end(xp_deserializer_t* deserializer);

xp_error_t xp_deserialize_object_begin(xp_deserializer_t* deserializer, char** type);
xp_error_t xp_deserialize_object_field(xp_deserializer_t* deserializer, char** name, xp_data_type_t* type);
xp_error_t xp_deserialize_object_end(xp_deserializer_t* deserializer);

xp_error_t xp_deserialize_map_begin(xp_deserializer_t* deserializer, uint32_t* size);
xp_error_t xp_deserialize_map_end(xp_deserializer_t* deserializer);

/* 获取序列化头部信息 */
xp_error_t xp_deserializer_get_header(xp_deserializer_t* deserializer, xp_serialized_header_t* header);

/* 检查是否还有更多数据 */
bool xp_deserializer_has_more(xp_deserializer_t* deserializer);

/* 获取当前位置 */
size_t xp_deserializer_get_position(xp_deserializer_t* deserializer);

/* 设置位置 */
xp_error_t xp_deserializer_set_position(xp_deserializer_t* deserializer, size_t position);

/* 序列化标志位 */
#define XP_SER_FLAG_COMPRESSED    0x01    /* 数据已压缩 */
#define XP_SER_FLAG_ENCRYPTED     0x02    /* 数据已加密 */
#define XP_SER_FLAG_CHECKSUM      0x04    /* 包含校验和 */
#define XP_SER_FLAG_VERSIONED     0x08    /* 包含版本信息 */

/* 序列化错误码 */
#define XP_SER_ERROR_INVALID_DATA    -1000  /* 无效数据 */
#define XP_SER_ERROR_BUFFER_TOO_SMALL -1001  /* 缓冲区太小 */
#define XP_SER_ERROR_TYPE_MISMATCH    -1002  /* 类型不匹配 */
#define XP_SER_ERROR_END_OF_DATA      -1003  /* 数据结束 */
#define XP_SER_ERROR_CORRUPTED        -1004  /* 数据损坏 */
#define XP_SER_ERROR_UNSUPPORTED      -1005  /* 不支持的操作 */

#endif /* XP_SERIALIZATION_H */