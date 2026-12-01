#ifndef CPPACL_QUERY_PARAMS_H
#define CPPACL_QUERY_PARAMS_H

#include <stdint.h>

/** IPv4 query keys in host byte order. */
struct query_params {
    uint32_t src_ip;
    uint32_t dst_ip;
    uint16_t src_port;
    uint16_t dst_port;
    uint8_t protocol;
};

#endif
