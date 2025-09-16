/**
 * @file spm_xp_serialization.h
 * @brief Cross-platform shared memory serialization interface
 */

#ifndef SPM_XP_SERIALIZATION_H
#define SPM_XP_SERIALIZATION_H

#include "spm_xp_shm.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* 数据类型枚举 */
typedef enum {
    SPM_XP_DT_NULL = 0,
    SPM_XP_DT_BOOL,
    SPM_XP_DT_INT8,
    SPM_XP_DT_INT16,
    SPM_XP_DT_INT32,
    SPM_XP_DT_INT64,
    SPM_XP_DT_UINT8,
    SPM_XP_DT_UINT16,
    SPM_XP_DT_UINT32,
    SPM_XP_DT_UINT64,
    SPM_XP_DT_FLOAT,
    SPM_XP_DT_DOUBLE,
    SPM_XP_DT_STRING,
    SPM_XP_DT_BINARY,
    SPM_XP_DT_ARRAY,
    SPM_XP_DT_OBJECT,
    SPM_XP_DT_MAP
} spm_xp_data_type_t;

/* 序列化头部 */
typedef struct {
    uint32_t magic;           /* 魔数 */
    uint32_t version;         /* 版本号 */
    uint32_t flags;           /* 标志位 */
    uint32_t checksum;        /* 校验和 */
    uint64_t timestamp;       /* 时间戳 */
    uint32_t data_size;       /* 数据大小 */
    uint32_t header_size;     /* 头部大小 */
    spm_xp_data_type_t root_type; /* 根数据类型 */
} spm_xp_serialized_header_t;

/* 序列化器接口 */
typedef struct spm_xp_serializer spm_xp_serializer_t;

/* 创建序列化器 */
spm_xp_error_t spm_xp_serializer_create(spm_xp_serializer_t** serializer, uint32_t flags);

/* 销毁序列化器 */
void spm_xp_serializer_destroy(spm_xp_serializer_t* serializer);

/* 序列化基本类型 */
spm_xp_error_t spm_xp_serialize_bool(spm_xp_serializer_t* serializer, bool value);
spm_xp_error_t spm_xp_serialize_int8(spm_xp_serializer_t* serializer, int8_t value);
spm_xp_error_t spm_xp_serialize_int16(spm_xp_serializer_t* serializer, int16_t value);
spm_xp_error_t spm_xp_serialize_int32(spm_xp_serializer_t* serializer, int32_t value);
spm_xp_error_t spm_xp_serialize_int64(spm_xp_serializer_t* serializer, int64_t value);
spm_xp_error_t spm_xp_serialize_uint8(spm_xp_serializer_t* serializer, uint8_t value);
spm_xp_error_t spm_xp_serialize_uint16(spm_xp_serializer_t* serializer, uint16_t value);
spm_xp_error_t spm_xp_serialize_uint32(spm_xp_serializer_t* serializer, uint32_t value);
spm_xp_error_t spm_xp_serialize_uint64(spm_xp_serializer_t* serializer, uint64_t value);
spm_xp_error_t spm_xp_serialize_float(spm_xp_serializer_t* serializer, float value);
spm_xp_error_t spm_xp_serialize_double(spm_xp_serializer_t* serializer, double value);
spm_xp_error_t spm_xp_serialize_string(spm_xp_serializer_t* serializer, const char* value);
spm_xp_error_t spm_xp_serialize_binary(spm_xp_serializer_t* serializer, const void* data, size_t size);

/* 序列化复杂数据结构 */
spm_xp_error_t spm_xp_serialize_array_begin(spm_xp_serializer_t* serializer, uint32_t size);
spm_xp_error_t spm_xp_serialize_array_end(spm_xp_serializer_t* serializer);

spm_xp_error_t spm_xp_serialize_object_begin(spm_xp_serializer_t* serializer, const char* type);
spm_xp_error_t spm_xp_serialize_object_field(spm_xp_serializer_t* serializer, const char* name, spm_xp_data_type_t type);
spm_xp_error_t spm_xp_serialize_object_end(spm_xp_serializer_t* serializer);

spm_xp_error_t spm_xp_serialize_map_begin(spm_xp_serializer_t* serializer, uint32_t size);
spm_xp_error_t spm_xp_serialize_map_end(spm_xp_serializer_t* serializer);

/* 获取序列化结果 */
spm_xp_error_t spm_xp_serializer_get_data(spm_xp_serializer_t* serializer, void** data, size_t* size);

/* 重置序列化器 */
spm_xp_error_t spm_xp_serializer_reset(spm_xp_serializer_t* serializer);

/* 反序列化器接口 */
typedef struct spm_xp_deserializer spm_xp_deserializer_t;

/* 创建反序列化器 */
spm_xp_error_t spm_xp_deserializer_create(spm_xp_deserializer_t** deserializer, const void* data, size_t size);

/* 销毁反序列化器 */
void spm_xp_deserializer_destroy(spm_xp_deserializer_t* deserializer);

/* 反序列化基本类型 */
spm_xp_error_t spm_xp_deserialize_bool(spm_xp_deserializer_t* deserializer, bool* value);
spm_xp_error_t spm_xp_deserialize_int8(spm_xp_deserializer_t* deserializer, int8_t* value);
spm_xp_error_t spm_xp_deserialize_int16(spm_xp_deserializer_t* deserializer, int16_t* value);
spm_xp_error_t spm_xp_deserialize_int32(spm_xp_deserializer_t* deserializer, int32_t* value);
spm_xp_error_t spm_xp_deserialize_int64(spm_xp_deserializer_t* deserializer, int64_t* value);
spm_xp_error_t spm_xp_deserialize_uint8(spm_xp_deserializer_t* deserializer, uint8_t* value);
spm_xp_error_t spm_xp_deserialize_uint16(spm_xp_deserializer_t* deserializer, uint16_t* value);
spm_xp_error_t spm_xp_deserialize_uint32(spm_xp_deserializer_t* deserializer, uint32_t* value);
spm_xp_error_t spm_xp_deserialize_uint64(spm_xp_deserializer_t* deserializer, uint64_t* value);
spm_xp_error_t spm_xp_deserialize_float(spm_xp_deserializer_t* deserializer, float* value);
spm_xp_error_t spm_xp_deserialize_double(spm_xp_deserializer_t* deserializer, double* value);
spm_xp_error_t spm_xp_deserialize_string(spm_xp_deserializer_t* deserializer, char** value);
spm_xp_error_t spm_xp_deserialize_binary(spm_xp_deserializer_t* deserializer, void** data, size_t* size);

/* 反序列化复杂数据结构 */
spm_xp_error_t spm_xp_deserialize_array_begin(spm_xp_deserializer_t* deserializer, uint32_t* size);
spm_xp_error_t spm_xp_deserialize_array_end(spm_xp_deserializer_t* deserializer);

spm_xp_error_t spm_xp_deserialize_object_begin(spm_xp_deserializer_t* deserializer, char** type);
spm_xp_error_t spm_xp_deserialize_object_field(spm_xp_deserializer_t* deserializer, char** name, spm_xp_data_type_t* type);
spm_xp_error_t spm_xp_deserialize_object_end(spm_xp_deserializer_t* deserializer);

spm_xp_error_t spm_xp_deserialize_map_begin(spm_xp_deserializer_t* deserializer, uint32_t* size);
spm_xp_error_t spm_xp_deserialize_map_end(spm_xp_deserializer_t* deserializer);

/* 获取序列化头部信息 */
spm_xp_error_t spm_xp_deserializer_get_header(spm_xp_deserializer_t* deserializer, spm_xp_serialized_header_t* header);

/* 检查是否还有更多数据 */
bool spm_xp_deserializer_has_more(spm_xp_deserializer_t* deserializer);

/* 获取当前位置 */
size_t spm_xp_deserializer_get_position(spm_xp_deserializer_t* deserializer);

/* 设置位置 */
spm_xp_error_t spm_xp_deserializer_set_position(spm_xp_deserializer_t* deserializer, size_t position);

/* 序列化标志位 */
#define SPM_XP_SER_FLAG_COMPRESSED    0x01    /* 数据已压缩 */
#define SPM_XP_SER_FLAG_ENCRYPTED     0x02    /* 数据已加密 */
#define SPM_XP_SER_FLAG_CHECKSUM      0x04    /* 包含校验和 */
#define SPM_XP_SER_FLAG_VERSIONED     0x08    /* 包含版本信息 */

/* 序列化错误码 */
#define SPM_XP_SER_ERROR_INVALID_DATA    -1000  /* 无效数据 */
#define SPM_XP_SER_ERROR_BUFFER_TOO_SMALL -1001  /* 缓冲区太小 */
#define SPM_XP_SER_ERROR_TYPE_MISMATCH    -1002  /* 类型不匹配 */
#define SPM_XP_SER_ERROR_END_OF_DATA      -1003  /* 数据结束 */
#define SPM_XP_SER_ERROR_CORRUPTED        -1004  /* 数据损坏 */
#define SPM_XP_SER_ERROR_UNSUPPORTED      -1005  /* 不支持的操作 */

#endif /* SPM_XP_SERIALIZATION_H */