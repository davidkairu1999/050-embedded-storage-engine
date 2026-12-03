#include "internal.h"
#include <string.h>
uint16_t fmt_u16(const unsigned char *p)
{ return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8)); }
uint32_t fmt_u32(const unsigned char *p)
{
    uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i) value |= (uint32_t)p[i] << (8U * i);
    return value;
}
uint64_t fmt_u64(const unsigned char *p)
{
    uint64_t value = 0;
    for (unsigned i = 0; i < 8; ++i) value |= (uint64_t)p[i] << (8U * i);
    return value;
}
void fmt_set16(unsigned char *p, uint16_t value)
{ for (unsigned i = 0; i < 2; ++i) p[i] = (unsigned char)(value >> (8U * i)); }
void fmt_set32(unsigned char *p, uint32_t value)
{ for (unsigned i = 0; i < 4; ++i) p[i] = (unsigned char)(value >> (8U * i)); }
void fmt_set64(unsigned char *p, uint64_t value)
{ for (unsigned i = 0; i < 8; ++i) p[i] = (unsigned char)(value >> (8U * i)); }
uint32_t fmt_crc_update(uint32_t crc, const unsigned char *data, size_t length)
{
    for (size_t i = 0; i < length; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1U) ? UINT32_C(0xedb88320) : 0U);
    }
    return crc;
}
uint32_t fmt_crc(const unsigned char *data, size_t length)
{ return fmt_crc_update(UINT32_MAX, data, length) ^ UINT32_MAX; }
int fmt_key(const char *key, size_t *length)
{
    if (key == NULL) return 0;
    size_t n = 0;
    while (n <= DB_MAX_KEY && key[n] != '\0') {
        unsigned char c = (unsigned char)key[n++];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')) return 0;
    }
    if (n == 0 || n > DB_MAX_KEY) return 0;
    *length = n;
    return 1;
}
void fmt_header(unsigned char *out)
{
    memset(out, 0, DB_HEADER_SIZE);
    memcpy(out, "P100DB01", 8);
    fmt_set32(out + 8, 1); fmt_set32(out + 12, DB_HEADER_SIZE);
    fmt_set32(out + 28, fmt_crc(out, 28));
}
int fmt_header_valid(const unsigned char *h)
{
    return memcmp(h, "P100DB01", 8) == 0 && fmt_u32(h + 8) == 1 &&
           fmt_u32(h + 12) == DB_HEADER_SIZE && fmt_u64(h + 16) == 0 &&
           fmt_u32(h + 24) == 0 && fmt_u32(h + 28) == fmt_crc(h, 28);
}
