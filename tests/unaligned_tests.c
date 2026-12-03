/*
 * SpanDSP - a series of DSP components for telephony
 *
 * unaligned_tests.c - Tests for the network byte order access functions.
 *
 * Written by Andrey Volk <andywolk@gmail.com>
 *
 * Copyright (C) 2026 Andrey Volk
 *
 * All rights reserved.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2, as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

/*! \file */

/*! \page unaligned_tests_page Network byte order access tests
\section unaligned_tests_page_sec_1 What does it do?
These tests check that the put_net_unaligned_uintXX() functions write values
most significant byte first, and that the get_net_unaligned_uintXX() functions
read them back, at every offset from 0 to 7 in a byte buffer. For example,
put_net_unaligned_uint16() must store 0xFEDC as the bytes FE DC on any host.
They also check that nothing outside the value's own bytes is written.
*/

#if defined(HAVE_CONFIG_H)
#include "config.h"
#endif

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <inttypes.h>

#include "spandsp/unaligned.h"

#define MAX_OFFSET  8
#define BUF_LEN     (8 + MAX_OFFSET)

static const uint8_t net_bytes[8] =
{
    0xFE, 0xDC, 0xBA, 0x98, 0x76, 0x54, 0x32, 0x10
};

static int failures = 0;

static void check_bytes(const char *name, int offset, const uint8_t *buf, const uint8_t *expected)
{
    int i;

    if (memcmp(buf, expected, BUF_LEN) == 0)
        return;
    /*endif*/
    printf("%s at offset %d wrote:   ", name, offset);
    for (i = 0;  i < BUF_LEN;  i++)
        printf(" %02x", buf[i]);
    /*endfor*/
    printf("\n%s at offset %d expected:", name, offset);
    for (i = 0;  i < BUF_LEN;  i++)
        printf(" %02x", expected[i]);
    /*endfor*/
    printf("\n");
    failures++;
}
/*- End of function --------------------------------------------------------*/

static void check_value(const char *name, int offset, uint64_t value, uint64_t expected)
{
    if (value == expected)
        return;
    /*endif*/
    printf("%s at offset %d read 0x%llx, expected 0x%llx\n",
           name,
           offset,
           (unsigned long long int) value,
           (unsigned long long int) expected);
    failures++;
}
/*- End of function --------------------------------------------------------*/

static void place_net_bytes(uint8_t *buf, int offset, int len)
{
    memset(buf, 0, BUF_LEN);
    memcpy(&buf[offset], net_bytes, len);
}
/*- End of function --------------------------------------------------------*/

int main(int argc, char *argv[])
{
    uint8_t buf[BUF_LEN];
    uint8_t expected[BUF_LEN];
    int offset;

    for (offset = 0;  offset < MAX_OFFSET;  offset++)
    {
        place_net_bytes(expected, offset, 2);
        memset(buf, 0, BUF_LEN);
        put_net_unaligned_uint16(&buf[offset], 0xFEDC);
        check_bytes("put_net_unaligned_uint16", offset, buf, expected);
        check_value("get_net_unaligned_uint16", offset, get_net_unaligned_uint16(&expected[offset]), 0xFEDC);

        place_net_bytes(expected, offset, 4);
        memset(buf, 0, BUF_LEN);
        put_net_unaligned_uint32(&buf[offset], 0xFEDCBA98);
        check_bytes("put_net_unaligned_uint32", offset, buf, expected);
        check_value("get_net_unaligned_uint32", offset, get_net_unaligned_uint32(&expected[offset]), 0xFEDCBA98);

        place_net_bytes(expected, offset, 8);
        memset(buf, 0, BUF_LEN);
        put_net_unaligned_uint64(&buf[offset], 0xFEDCBA9876543210ULL);
        check_bytes("put_net_unaligned_uint64", offset, buf, expected);
        check_value("get_net_unaligned_uint64", offset, get_net_unaligned_uint64(&expected[offset]), 0xFEDCBA9876543210ULL);
    }
    /*endfor*/

    if (failures)
    {
        printf("Tests failed - %d problems\n", failures);
        exit(2);
    }
    /*endif*/
    printf("Tests passed.\n");
    return 0;
}
/*- End of function --------------------------------------------------------*/
/*- End of file ------------------------------------------------------------*/
