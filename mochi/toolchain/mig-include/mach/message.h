/* Host-side view of the Mach message layout, just enough for migcom. */
#pragma once
#include <stdint.h>
#include <sys/types.h>
typedef unsigned int mach_msg_descriptor_type_t, mach_msg_copy_options_t;
typedef unsigned int natural_t; typedef int integer_t; typedef int kern_return_t; typedef int mach_error_t;
typedef natural_t mach_port_t, mach_port_name_t, mach_port_seqno_t, mach_msg_bits_t, mach_msg_size_t, mach_msg_type_number_t;
typedef natural_t mach_msg_trailer_type_t, mach_msg_trailer_size_t, mach_msg_type_size_t;
typedef int mach_msg_id_t, mach_msg_option_t; typedef uint32_t mach_msg_type_name_t;
typedef uint64_t mach_vm_address_t;
typedef struct { unsigned val[2]; } security_token_t;
typedef struct { unsigned val[8]; } audit_token_t;
typedef struct { mach_msg_bits_t msgh_bits; mach_msg_size_t msgh_size; mach_port_t msgh_remote_port, msgh_local_port; mach_port_name_t msgh_voucher_port; mach_msg_id_t msgh_id; } mach_msg_header_t;
typedef struct { mach_msg_size_t msgh_descriptor_count; } mach_msg_body_t;
typedef struct { mach_port_t name; mach_msg_size_t pad1; unsigned pad2:16, disposition:8, type:8; } mach_msg_port_descriptor_t;
#pragma pack(push, 4)
typedef struct { void *address; unsigned deallocate:8, copy:8, pad1:8, type:8; mach_msg_size_t size; } mach_msg_ool_descriptor_t;
typedef struct { void *address; unsigned deallocate:8, copy:8, disposition:8, type:8; mach_msg_size_t count; } mach_msg_ool_ports_descriptor_t;
#pragma pack(pop)
typedef union { mach_msg_port_descriptor_t port; mach_msg_ool_descriptor_t out_of_line; mach_msg_ool_ports_descriptor_t ool_ports; } mach_msg_descriptor_t;
typedef struct { uint8_t mig_vers, if_vers, reserved1, mig_encoding, int_rep, char_rep, float_rep, reserved2; } NDR_record_t;
#define MACH_PORT_NULL 0
#define MACH_MSG_SUCCESS 0
#define MACH_MSGH_BITS_COMPLEX 0x80000000U
#define MACH_MSG_TYPE_MOVE_RECEIVE      16      
#define MACH_MSG_TYPE_MOVE_SEND         17      
#define MACH_MSG_TYPE_MOVE_SEND_ONCE    18      
#define MACH_MSG_TYPE_COPY_SEND         19      
#define MACH_MSG_TYPE_MAKE_SEND         20      
#define MACH_MSG_TYPE_MAKE_SEND_ONCE    21      
#define MACH_MSG_TYPE_COPY_RECEIVE      22      
#define MACH_MSG_TYPE_DISPOSE_RECEIVE   24      
#define MACH_MSG_TYPE_DISPOSE_SEND      25      
#define MACH_MSG_TYPE_DISPOSE_SEND_ONCE 26      
#define MACH_MSG_PHYSICAL_COPY          0
#define MACH_MSG_VIRTUAL_COPY           1
#define MACH_MSG_ALLOCATE               2
#define MACH_MSG_OVERWRITE              3       
#define MACH_MSG_PORT_DESCRIPTOR                0
#define MACH_MSG_OOL_DESCRIPTOR                 1
#define MACH_MSG_OOL_PORTS_DESCRIPTOR           2
#define MACH_MSG_OOL_VOLATILE_DESCRIPTOR        3
#define MACH_MSG_GUARDED_PORT_DESCRIPTOR        4
#define MACH_MSG_TYPE_PORT_NONE         0
#define MACH_MSG_TYPE_PORT_NAME         15
#define MACH_MSG_TYPE_PORT_RECEIVE      MACH_MSG_TYPE_MOVE_RECEIVE
#define MACH_MSG_TYPE_PORT_SEND         MACH_MSG_TYPE_MOVE_SEND
#define MACH_MSG_TYPE_PORT_SEND_ONCE    MACH_MSG_TYPE_MOVE_SEND_ONCE
#define MACH_MSG_TYPE_LAST              22              
#define MACH_MSG_TYPE_POLYMORPHIC       ((mach_msg_type_name_t) -1)
#define MACH_MSG_TYPE_PORT_ANY(x)               (((x) >= MACH_MSG_TYPE_MOVE_RECEIVE) && ((x) <= MACH_MSG_TYPE_MAKE_SEND_ONCE))
#define MACH_MSG_TYPE_PORT_ANY_SEND(x)          (((x) >= MACH_MSG_TYPE_MOVE_SEND) && ((x) <= MACH_MSG_TYPE_MAKE_SEND_ONCE))
#define MACH_MSG_TYPE_PORT_ANY_RIGHT(x)         (((x) >= MACH_MSG_TYPE_MOVE_RECEIVE) && ((x) <= MACH_MSG_TYPE_MOVE_SEND_ONCE))
