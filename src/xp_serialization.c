/**
 * @file xp_serialization.c
 * @brief Cross-platform shared memory serialization implementation
 */

#include "xp_serialization.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <assert.h>

/* 序列化魔数 */
#define XP_SER_MAGIC  0x53455200  /* "SER\0" */

/* 序列化版本 */
#define XP_SER_VERSION  1

/* 序列化头部大小 */
#define XP_SER_HEADER_SIZE  (sizeof(xp_serialized_header_t))

/* 初始缓冲区大小 */
#define XP_SER_INITIAL_BUFFER_SIZE  1024

/* 缓冲区增长因子 */
#define XP_SER_GROWTH_FACTOR  2.0

/* 序列化器结构 */
struct xp_serializer {
    uint8_t* buffer;          /* 序列化缓冲区 */
    size_t buffer_size;       /* 缓冲区大小 */
    size_t position;          /* 当前位置 */
    uint32_t flags;          /* 序列化标志 */
    bool owns_buffer;        /* 是否拥有缓冲区 */
    
    /* 嵌套结构栈 */
    struct {
        xp_data_type_t type;  /* 结构类型 */
        uint32_t count;       /* 元素计数 */
        size_t start_pos;     /* 起始位置 */
    } stack[16];
    int stack_depth;         /* 栈深度 */
};

/* 反序列化器结构 */
struct xp_deserializer {
    const uint8_t* buffer;   /* 反序列化缓冲区 */
    size_t buffer_size;       /* 缓冲区大小 */
    size_t position;          /* 当前位置 */
    xp_serialized_header_t header;  /* 序列化头部 */
    
    /* 嵌套结构栈 */
    struct {
        xp_data_type_t type;  /* 结构类型 */
        uint32_t count;       /* 元素计数 */
        uint32_t current;     /* 当前元素索引 */
    } stack[16];
    int stack_depth;         /* 栈深度 */
};

/* 工具函数：确保缓冲区有足够空间 */
static xp_error_t ensure_buffer_space(xp_serializer_t* serializer, size_t required) {
    if (serializer->position + required <= serializer->buffer_size) {
        return XP_SUCCESS;
    }
    
    if (!serializer->owns_buffer) {
        return XP_SER_ERROR_BUFFER_TOO_SMALL;
    }
    
    size_t new_size = serializer->buffer_size;
    while (new_size < serializer->position + required) {
        new_size = (size_t)(new_size * XP_SER_GROWTH_FACTOR);
    }
    
    uint8_t* new_buffer = realloc(serializer->buffer, new_size);
    if (!new_buffer) {
        return XP_ERROR_OUT_OF_MEMORY;
    }
    
    serializer->buffer = new_buffer;
    serializer->buffer_size = new_size;
    
    return XP_SUCCESS;
}

/* 工具函数：写入数据 */
static xp_error_t write_data(xp_serializer_t* serializer, const void* data, size_t size) {
    xp_error_t err = ensure_buffer_space(serializer, size);
    if (err != XP_SUCCESS) {
        return err;
    }
    
    memcpy(serializer->buffer + serializer->position, data, size);
    serializer->position += size;
    
    return XP_SUCCESS;
}

/* 工具函数：读取数据 */
static xp_error_t read_data(xp_deserializer_t* deserializer, void* data, size_t size) {
    if (deserializer->position + size > deserializer->buffer_size) {
        return XP_SER_ERROR_END_OF_DATA;
    }
    
    memcpy(data, deserializer->buffer + deserializer->position, size);
    deserializer->position += size;
    
    return XP_SUCCESS;
}

/* 工具函数：计算校验和 */
static uint32_t calculate_checksum(const void* data, size_t size) {
    const uint8_t* bytes = (const uint8_t*)data;
    uint32_t crc = 0xFFFFFFFF;
    
    for (size_t i = 0; i < size; i++) {
        crc ^= bytes[i];
        for (int j = 0; j < 8; j++) {
            crc = (crc >> 1) ^ (0xEDB88320 & -(crc & 1));
        }
    }
    
    return ~crc;
}

/* 创建序列化器 */
xp_error_t xp_serializer_create(xp_serializer_t** serializer, uint32_t flags) {
    if (!serializer) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    xp_serializer_t* ser = calloc(1, sizeof(xp_serializer_t));
    if (!ser) {
        return XP_ERROR_OUT_OF_MEMORY;
    }
    
    ser->buffer = malloc(XP_SER_INITIAL_BUFFER_SIZE);
    if (!ser->buffer) {
        free(ser);
        return XP_ERROR_OUT_OF_MEMORY;
    }
    
    ser->buffer_size = XP_SER_INITIAL_BUFFER_SIZE;
    ser->position = 0;
    ser->flags = flags;
    ser->owns_buffer = true;
    ser->stack_depth = 0;
    
    /* 写入序列化头部 */
    xp_serialized_header_t header = {
        .magic = XP_SER_MAGIC,
        .version = XP_SER_VERSION,
        .flags = flags,
        .checksum = 0,
        .timestamp = xp_get_timestamp_us(),
        .data_size = 0,
        .header_size = XP_SER_HEADER_SIZE,
        .root_type = XP_DT_NULL
    };
    
    xp_error_t err = write_data(ser, &header, sizeof(header));
    if (err != XP_SUCCESS) {
        free(ser->buffer);
        free(ser);
        return err;
    }
    
    *serializer = ser;
    return XP_SUCCESS;
}

/* 销毁序列化器 */
void xp_serializer_destroy(xp_serializer_t* serializer) {
    if (serializer) {
        if (serializer->owns_buffer && serializer->buffer) {
            free(serializer->buffer);
        }
        free(serializer);
    }
}

/* 序列化布尔值 */
xp_error_t xp_serialize_bool(xp_serializer_t* serializer, bool value) {
    if (!serializer) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    uint8_t data = value ? 1 : 0;
    return write_data(serializer, &data, sizeof(data));
}

/* 序列化8位整数 */
xp_error_t xp_serialize_int8(xp_serializer_t* serializer, int8_t value) {
    if (!serializer) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    return write_data(serializer, &value, sizeof(value));
}

/* 序列化16位整数 */
xp_error_t xp_serialize_int16(xp_serializer_t* serializer, int16_t value) {
    if (!serializer) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    return write_data(serializer, &value, sizeof(value));
}

/* 序列化32位整数 */
xp_error_t xp_serialize_int32(xp_serializer_t* serializer, int32_t value) {
    if (!serializer) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    return write_data(serializer, &value, sizeof(value));
}

/* 序列化64位整数 */
xp_error_t xp_serialize_int64(xp_serializer_t* serializer, int64_t value) {
    if (!serializer) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    return write_data(serializer, &value, sizeof(value));
}

/* 序列化8位无符号整数 */
xp_error_t xp_serialize_uint8(xp_serializer_t* serializer, uint8_t value) {
    if (!serializer) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    return write_data(serializer, &value, sizeof(value));
}

/* 序列化16位无符号整数 */
xp_error_t xp_serialize_uint16(xp_serializer_t* serializer, uint16_t value) {
    if (!serializer) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    return write_data(serializer, &value, sizeof(value));
}

/* 序列化32位无符号整数 */
xp_error_t xp_serialize_uint32(xp_serializer_t* serializer, uint32_t value) {
    if (!serializer) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    return write_data(serializer, &value, sizeof(value));
}

/* 序列化64位无符号整数 */
xp_error_t xp_serialize_uint64(xp_serializer_t* serializer, uint64_t value) {
    if (!serializer) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    return write_data(serializer, &value, sizeof(value));
}

/* 序列化浮点数 */
xp_error_t xp_serialize_float(xp_serializer_t* serializer, float value) {
    if (!serializer) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    return write_data(serializer, &value, sizeof(value));
}

/* 序列化双精度浮点数 */
xp_error_t xp_serialize_double(xp_serializer_t* serializer, double value) {
    if (!serializer) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    return write_data(serializer, &value, sizeof(value));
}

/* 序列化字符串 */
xp_error_t xp_serialize_string(xp_serializer_t* serializer, const char* value) {
    if (!serializer || !value) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    uint32_t length = (uint32_t)strlen(value);
    xp_error_t err = write_data(serializer, &length, sizeof(length));
    if (err != XP_SUCCESS) {
        return err;
    }
    
    return write_data(serializer, value, length);
}

/* 序列化二进制数据 */
xp_error_t xp_serialize_binary(xp_serializer_t* serializer, const void* data, size_t size) {
    if (!serializer || (!data && size > 0)) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    uint32_t length = (uint32_t)size;
    xp_error_t err = write_data(serializer, &length, sizeof(length));
    if (err != XP_SUCCESS) {
        return err;
    }
    
    if (size > 0) {
        err = write_data(serializer, data, size);
        if (err != XP_SUCCESS) {
            return err;
        }
    }
    
    return XP_SUCCESS;
}

/* 开始序列化数组 */
xp_error_t xp_serialize_array_begin(xp_serializer_t* serializer, uint32_t size) {
    if (!serializer) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    if (serializer->stack_depth >= 16) {
        return XP_SER_ERROR_UNSUPPORTED;
    }
    
    /* 写入数组大小 */
    xp_error_t err = write_data(serializer, &size, sizeof(size));
    if (err != XP_SUCCESS) {
        return err;
    }
    
    /* 压入栈 */
    serializer->stack[serializer->stack_depth].type = XP_DT_ARRAY;
    serializer->stack[serializer->stack_depth].count = size;
    serializer->stack[serializer->stack_depth].start_pos = serializer->position;
    serializer->stack_depth++;
    
    return XP_SUCCESS;
}

/* 结束序列化数组 */
xp_error_t xp_serialize_array_end(xp_serializer_t* serializer) {
    if (!serializer || serializer->stack_depth == 0) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* 检查栈顶是否是数组 */
    if (serializer->stack[serializer->stack_depth - 1].type != XP_DT_ARRAY) {
        return XP_SER_ERROR_TYPE_MISMATCH;
    }
    
    /* 弹出栈 */
    serializer->stack_depth--;
    
    return XP_SUCCESS;
}

/* 开始序列化对象 */
xp_error_t xp_serialize_object_begin(xp_serializer_t* serializer, const char* type) {
    if (!serializer || !type) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    if (serializer->stack_depth >= 16) {
        return XP_SER_ERROR_UNSUPPORTED;
    }
    
    /* 写入类型字符串 */
    xp_error_t err = xp_serialize_string(serializer, type);
    if (err != XP_SUCCESS) {
        return err;
    }
    
    /* 压入栈 */
    serializer->stack[serializer->stack_depth].type = XP_DT_OBJECT;
    serializer->stack[serializer->stack_depth].count = 0;  /* 将在字段添加时递增 */
    serializer->stack[serializer->stack_depth].start_pos = serializer->position;
    serializer->stack_depth++;
    
    return XP_SUCCESS;
}

/* 序列化对象字段 */
xp_error_t xp_serialize_object_field(xp_serializer_t* serializer, const char* name, xp_data_type_t type) {
    if (!serializer || !name || serializer->stack_depth == 0) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* 检查栈顶是否是对象 */
    if (serializer->stack[serializer->stack_depth - 1].type != XP_DT_OBJECT) {
        return XP_SER_ERROR_TYPE_MISMATCH;
    }
    
    /* 写入字段名 */
    xp_error_t err = xp_serialize_string(serializer, name);
    if (err != XP_SUCCESS) {
        return err;
    }
    
    /* 写入字段类型 */
    err = write_data(serializer, &type, sizeof(type));
    if (err != XP_SUCCESS) {
        return err;
    }
    
    /* 递增字段计数 */
    serializer->stack[serializer->stack_depth - 1].count++;
    
    return XP_SUCCESS;
}

/* 结束序列化对象 */
xp_error_t xp_serialize_object_end(xp_serializer_t* serializer) {
    if (!serializer || serializer->stack_depth == 0) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* 检查栈顶是否是对象 */
    if (serializer->stack[serializer->stack_depth - 1].type != XP_DT_OBJECT) {
        return XP_SER_ERROR_TYPE_MISMATCH;
    }
    
    /* 弹出栈 */
    serializer->stack_depth--;
    
    return XP_SUCCESS;
}

/* 开始序列化映射 */
xp_error_t xp_serialize_map_begin(xp_serializer_t* serializer, uint32_t size) {
    if (!serializer) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    if (serializer->stack_depth >= 16) {
        return XP_SER_ERROR_UNSUPPORTED;
    }
    
    /* 写入映射大小 */
    xp_error_t err = write_data(serializer, &size, sizeof(size));
    if (err != XP_SUCCESS) {
        return err;
    }
    
    /* 压入栈 */
    serializer->stack[serializer->stack_depth].type = XP_DT_MAP;
    serializer->stack[serializer->stack_depth].count = size;
    serializer->stack[serializer->stack_depth].start_pos = serializer->position;
    serializer->stack_depth++;
    
    return XP_SUCCESS;
}

/* 结束序列化映射 */
xp_error_t xp_serialize_map_end(xp_serializer_t* serializer) {
    if (!serializer || serializer->stack_depth == 0) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* 检查栈顶是否是映射 */
    if (serializer->stack[serializer->stack_depth - 1].type != XP_DT_MAP) {
        return XP_SER_ERROR_TYPE_MISMATCH;
    }
    
    /* 弹出栈 */
    serializer->stack_depth--;
    
    return XP_SUCCESS;
}

/* 获取序列化结果 */
xp_error_t xp_serializer_get_data(xp_serializer_t* serializer, void** data, size_t* size) {
    if (!serializer || !data || !size) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* 更新头部信息 */
    xp_serialized_header_t* header = (xp_serialized_header_t*)serializer->buffer;
    header->data_size = (uint32_t)(serializer->position - XP_SER_HEADER_SIZE);
    
    /* 确定根类型 */
    if (serializer->stack_depth > 0) {
        header->root_type = serializer->stack[0].type;
    } else if (header->data_size > 0) {
        /* 如果没有嵌套结构但有数据，假设是原始数据类型 */
        header->root_type = XP_DT_BINARY;
    }
    
    /* 计算校验和 */
    if (serializer->flags & XP_SER_FLAG_CHECKSUM) {
        header->checksum = calculate_checksum(
            serializer->buffer + XP_SER_HEADER_SIZE, 
            header->data_size
        );
    }
    
    *data = serializer->buffer;
    *size = serializer->position;
    
    return XP_SUCCESS;
}

/* 重置序列化器 */
xp_error_t xp_serializer_reset(xp_serializer_t* serializer) {
    if (!serializer) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* 重置位置 */
    serializer->position = 0;
    serializer->stack_depth = 0;
    
    /* 重新写入头部 */
    xp_serialized_header_t header = {
        .magic = XP_SER_MAGIC,
        .version = XP_SER_VERSION,
        .flags = serializer->flags,
        .checksum = 0,
        .timestamp = xp_get_timestamp_us(),
        .data_size = 0,
        .header_size = XP_SER_HEADER_SIZE,
        .root_type = XP_DT_NULL
    };
    
    return write_data(serializer, &header, sizeof(header));
}

/* 创建反序列化器 */
xp_error_t xp_deserializer_create(xp_deserializer_t** deserializer, const void* data, size_t size) {
    if (!deserializer || !data || size < sizeof(xp_serialized_header_t)) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    xp_deserializer_t* des = calloc(1, sizeof(xp_deserializer_t));
    if (!des) {
        return XP_ERROR_OUT_OF_MEMORY;
    }
    
    /* 复制头部 */
    memcpy(&des->header, data, sizeof(xp_serialized_header_t));
    
    /* 验证头部 */
    if (des->header.magic != XP_SER_MAGIC) {
        free(des);
        return XP_SER_ERROR_CORRUPTED;
    }
    
    if (des->header.version != XP_SER_VERSION) {
        free(des);
        return XP_SER_ERROR_UNSUPPORTED;
    }
    
    if (des->header.header_size != XP_SER_HEADER_SIZE) {
        free(des);
        return XP_SER_ERROR_CORRUPTED;
    }
    
    if (des->header.data_size + XP_SER_HEADER_SIZE > size) {
        free(des);
        return XP_SER_ERROR_CORRUPTED;
    }
    
    /* 验证校验和 */
    if (des->header.flags & XP_SER_FLAG_CHECKSUM) {
        uint32_t calculated = calculate_checksum(
            (const uint8_t*)data + XP_SER_HEADER_SIZE, 
            des->header.data_size
        );
        
        if (calculated != des->header.checksum) {
            free(des);
            return XP_SER_ERROR_CORRUPTED;
        }
    }
    
    des->buffer = (const uint8_t*)data;
    des->buffer_size = size;
    des->position = XP_SER_HEADER_SIZE;
    des->stack_depth = 0;
    
    *deserializer = des;
    return XP_SUCCESS;
}

/* 销毁反序列化器 */
void xp_deserializer_destroy(xp_deserializer_t* deserializer) {
    if (deserializer) {
        free(deserializer);
    }
}

/* 反序列化布尔值 */
xp_error_t xp_deserialize_bool(xp_deserializer_t* deserializer, bool* value) {
    if (!deserializer || !value) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    uint8_t data;
    xp_error_t err = read_data(deserializer, &data, sizeof(data));
    if (err != XP_SUCCESS) {
        return err;
    }
    
    *value = (data != 0);
    return XP_SUCCESS;
}

/* 反序列化8位整数 */
xp_error_t xp_deserialize_int8(xp_deserializer_t* deserializer, int8_t* value) {
    if (!deserializer || !value) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    return read_data(deserializer, value, sizeof(*value));
}

/* 反序列化16位整数 */
xp_error_t xp_deserialize_int16(xp_deserializer_t* deserializer, int16_t* value) {
    if (!deserializer || !value) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    return read_data(deserializer, value, sizeof(*value));
}

/* 反序列化32位整数 */
xp_error_t xp_deserialize_int32(xp_deserializer_t* deserializer, int32_t* value) {
    if (!deserializer || !value) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    return read_data(deserializer, value, sizeof(*value));
}

/* 反序列化64位整数 */
xp_error_t xp_deserialize_int64(xp_deserializer_t* deserializer, int64_t* value) {
    if (!deserializer || !value) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    return read_data(deserializer, value, sizeof(*value));
}

/* 反序列化8位无符号整数 */
xp_error_t xp_deserialize_uint8(xp_deserializer_t* deserializer, uint8_t* value) {
    if (!deserializer || !value) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    return read_data(deserializer, value, sizeof(*value));
}

/* 反序列化16位无符号整数 */
xp_error_t xp_deserialize_uint16(xp_deserializer_t* deserializer, uint16_t* value) {
    if (!deserializer || !value) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    return read_data(deserializer, value, sizeof(*value));
}

/* 反序列化32位无符号整数 */
xp_error_t xp_deserialize_uint32(xp_deserializer_t* deserializer, uint32_t* value) {
    if (!deserializer || !value) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    return read_data(deserializer, value, sizeof(*value));
}

/* 反序列化64位无符号整数 */
xp_error_t xp_deserialize_uint64(xp_deserializer_t* deserializer, uint64_t* value) {
    if (!deserializer || !value) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    return read_data(deserializer, value, sizeof(*value));
}

/* 反序列化浮点数 */
xp_error_t xp_deserialize_float(xp_deserializer_t* deserializer, float* value) {
    if (!deserializer || !value) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    return read_data(deserializer, value, sizeof(*value));
}

/* 反序列化双精度浮点数 */
xp_error_t xp_deserialize_double(xp_deserializer_t* deserializer, double* value) {
    if (!deserializer || !value) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    return read_data(deserializer, value, sizeof(*value));
}

/* 反序列化字符串 */
xp_error_t xp_deserialize_string(xp_deserializer_t* deserializer, char** value) {
    if (!deserializer || !value) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    uint32_t length;
    xp_error_t err = read_data(deserializer, &length, sizeof(length));
    if (err != XP_SUCCESS) {
        return err;
    }
    
    if (length == 0) {
        *value = strdup("");
        return *value ? XP_SUCCESS : XP_ERROR_OUT_OF_MEMORY;
    }
    
    if (deserializer->position + length > deserializer->buffer_size) {
        return XP_SER_ERROR_END_OF_DATA;
    }
    
    *value = malloc(length + 1);
    if (!*value) {
        return XP_ERROR_OUT_OF_MEMORY;
    }
    
    memcpy(*value, deserializer->buffer + deserializer->position, length);
    (*value)[length] = '\0';
    deserializer->position += length;
    
    return XP_SUCCESS;
}

/* 反序列化二进制数据 */
xp_error_t xp_deserialize_binary(xp_deserializer_t* deserializer, void** data, size_t* size) {
    if (!deserializer || !data || !size) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    uint32_t length;
    xp_error_t err = read_data(deserializer, &length, sizeof(length));
    if (err != XP_SUCCESS) {
        return err;
    }
    
    *size = length;
    
    if (length == 0) {
        *data = NULL;
        return XP_SUCCESS;
    }
    
    if (deserializer->position + length > deserializer->buffer_size) {
        return XP_SER_ERROR_END_OF_DATA;
    }
    
    *data = malloc(length);
    if (!*data) {
        return XP_ERROR_OUT_OF_MEMORY;
    }
    
    memcpy(*data, deserializer->buffer + deserializer->position, length);
    deserializer->position += length;
    
    return XP_SUCCESS;
}

/* 开始反序列化数组 */
xp_error_t xp_deserialize_array_begin(xp_deserializer_t* deserializer, uint32_t* size) {
    if (!deserializer || !size) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    if (deserializer->stack_depth >= 16) {
        return XP_SER_ERROR_UNSUPPORTED;
    }
    
    /* 读取数组大小 */
    xp_error_t err = read_data(deserializer, size, sizeof(*size));
    if (err != XP_SUCCESS) {
        return err;
    }
    
    /* 压入栈 */
    deserializer->stack[deserializer->stack_depth].type = XP_DT_ARRAY;
    deserializer->stack[deserializer->stack_depth].count = *size;
    deserializer->stack[deserializer->stack_depth].current = 0;
    deserializer->stack_depth++;
    
    return XP_SUCCESS;
}

/* 结束反序列化数组 */
xp_error_t xp_deserialize_array_end(xp_deserializer_t* deserializer) {
    if (!deserializer || deserializer->stack_depth == 0) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* 检查栈顶是否是数组 */
    if (deserializer->stack[deserializer->stack_depth - 1].type != XP_DT_ARRAY) {
        return XP_SER_ERROR_TYPE_MISMATCH;
    }
    
    /* 检查是否已读取所有元素 */
    if (deserializer->stack[deserializer->stack_depth - 1].current != 
        deserializer->stack[deserializer->stack_depth - 1].count) {
        return XP_SER_ERROR_END_OF_DATA;
    }
    
    /* 弹出栈 */
    deserializer->stack_depth--;
    
    return XP_SUCCESS;
}

/* 开始反序列化对象 */
xp_error_t xp_deserialize_object_begin(xp_deserializer_t* deserializer, char** type) {
    if (!deserializer || !type) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    if (deserializer->stack_depth >= 16) {
        return XP_SER_ERROR_UNSUPPORTED;
    }
    
    /* 读取类型字符串 */
    xp_error_t err = xp_deserialize_string(deserializer, type);
    if (err != XP_SUCCESS) {
        return err;
    }
    
    /* 压入栈 */
    deserializer->stack[deserializer->stack_depth].type = XP_DT_OBJECT;
    deserializer->stack[deserializer->stack_depth].count = 0;  /* 将在字段读取时递增 */
    deserializer->stack[deserializer->stack_depth].current = 0;
    deserializer->stack_depth++;
    
    return XP_SUCCESS;
}

/* 反序列化对象字段 */
xp_error_t xp_deserialize_object_field(xp_deserializer_t* deserializer, char** name, xp_data_type_t* type) {
    if (!deserializer || !name || !type || deserializer->stack_depth == 0) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* 检查栈顶是否是对象 */
    if (deserializer->stack[deserializer->stack_depth - 1].type != XP_DT_OBJECT) {
        return XP_SER_ERROR_TYPE_MISMATCH;
    }
    
    /* 读取字段名 */
    xp_error_t err = xp_deserialize_string(deserializer, name);
    if (err != XP_SUCCESS) {
        return err;
    }
    
    /* 读取字段类型 */
    err = read_data(deserializer, type, sizeof(*type));
    if (err != XP_SUCCESS) {
        free(*name);
        *name = NULL;
        return err;
    }
    
    /* 递增字段计数 */
    deserializer->stack[deserializer->stack_depth - 1].count++;
    deserializer->stack[deserializer->stack_depth - 1].current++;
    
    return XP_SUCCESS;
}

/* 结束反序列化对象 */
xp_error_t xp_deserialize_object_end(xp_deserializer_t* deserializer) {
    if (!deserializer || deserializer->stack_depth == 0) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* 检查栈顶是否是对象 */
    if (deserializer->stack[deserializer->stack_depth - 1].type != XP_DT_OBJECT) {
        return XP_SER_ERROR_TYPE_MISMATCH;
    }
    
    /* 弹出栈 */
    deserializer->stack_depth--;
    
    return XP_SUCCESS;
}

/* 开始反序列化映射 */
xp_error_t xp_deserialize_map_begin(xp_deserializer_t* deserializer, uint32_t* size) {
    if (!deserializer || !size) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    if (deserializer->stack_depth >= 16) {
        return XP_SER_ERROR_UNSUPPORTED;
    }
    
    /* 读取映射大小 */
    xp_error_t err = read_data(deserializer, size, sizeof(*size));
    if (err != XP_SUCCESS) {
        return err;
    }
    
    /* 压入栈 */
    deserializer->stack[deserializer->stack_depth].type = XP_DT_MAP;
    deserializer->stack[deserializer->stack_depth].count = *size;
    deserializer->stack[deserializer->stack_depth].current = 0;
    deserializer->stack_depth++;
    
    return XP_SUCCESS;
}

/* 结束反序列化映射 */
xp_error_t xp_deserialize_map_end(xp_deserializer_t* deserializer) {
    if (!deserializer || deserializer->stack_depth == 0) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    /* 检查栈顶是否是映射 */
    if (deserializer->stack[deserializer->stack_depth - 1].type != XP_DT_MAP) {
        return XP_SER_ERROR_TYPE_MISMATCH;
    }
    
    /* 检查是否已读取所有元素 */
    if (deserializer->stack[deserializer->stack_depth - 1].current != 
        deserializer->stack[deserializer->stack_depth - 1].count) {
        return XP_SER_ERROR_END_OF_DATA;
    }
    
    /* 弹出栈 */
    deserializer->stack_depth--;
    
    return XP_SUCCESS;
}

/* 获取序列化头部信息 */
xp_error_t xp_deserializer_get_header(xp_deserializer_t* deserializer, xp_serialized_header_t* header) {
    if (!deserializer || !header) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    memcpy(header, &deserializer->header, sizeof(xp_serialized_header_t));
    return XP_SUCCESS;
}

/* 检查是否还有更多数据 */
bool xp_deserializer_has_more(xp_deserializer_t* deserializer) {
    if (!deserializer) {
        return false;
    }
    
    return deserializer->position < deserializer->buffer_size;
}

/* 获取当前位置 */
size_t xp_deserializer_get_position(xp_deserializer_t* deserializer) {
    if (!deserializer) {
        return 0;
    }
    
    return deserializer->position;
}

/* 设置位置 */
xp_error_t xp_deserializer_set_position(xp_deserializer_t* deserializer, size_t position) {
    if (!deserializer || position > deserializer->buffer_size) {
        return XP_ERROR_INVALID_PARAM;
    }
    
    deserializer->position = position;
    return XP_SUCCESS;
}