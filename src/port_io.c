/*
 * 'src/port_io.c'
 * This file is part of Cozenage - https://github.com/DarrenKirby/cozenage
 * Copyright © 2026 Darren Kirby <darren@dragonbyte.ca>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "buffer.h"
#include "port_io.h"
#include "repr.h"
#include "types.h"

#include <errno.h>
#include <gc/gc.h>
#include <stdlib.h>
#include <string.h>


/* This interface maps the backend stores to the
 * frontend methods that act upon them. */

/* The character reader. */
ssize_t port_read_char(const Cell* p, UChar32* out_char, int* err)
{
    uint8_t buf[UTF8_MAX_LEN];

    const ssize_t status = p->port->vtable->read(buf, 1, p, err);
    if (status <= 0) { return status; } /* R_EOF or R_ERR. */

    const int len = utf8_len(buf[0]);
    if (len < 1) { *err = EILSEQ; return R_ERR; }

    if (len > 1) {
        const ssize_t got = p->port->vtable->read(buf + 1, len - 1, p, err);
        if (got != len - 1) {
            if (got != R_ERR) { *err = EILSEQ; } /* EOF mid-character. */
            return R_ERR;
        }
    }

    if (utf8_decode(buf, (size_t)len, out_char) == 0) {
        *err = EILSEQ;
        return R_ERR;
    }
    return R_OK;
}


/* These next 12 static functions are the actual handlers for the builtin
 * generic I/O procedures. They are specific to whether the backing store
 * is a file or memory.*/
static ssize_t file_write(const void* buf, const size_t len, const Cell* p, int* err)
{
    const size_t ret = fwrite(buf, 1, len, p->port->fh);
    if (ret != len) {
        *err = errno;
        return R_ERR;
    }
    return (int)ret;
}


static ssize_t file_read(void* buf, const size_t len, const Cell* p, int* err)
{
    const size_t ret = fread(buf, 1, len, p->port->fh);

    /* There were bytes to read, but not as many as asked for. */
    if ((ret > 0) && (ret < len)) {
        return (long)ret;
    }

    /* Check for EOF or error. */
    if (ret != len) {
        if (feof(p->port->fh)) {
            return R_EOF;
        }
        *err = errno;
        return R_ERR;
    }

    /* All bytes asked for were read. */
    return (int)ret;
}


static long file_tell(const Cell* p, int* err)
{
    const long ret = ftell(p->port->fh);
    if (ret < 0) {
        *err = errno;
        return R_ERR;
    }
    return ret;
}


static int file_seek(const Cell* p, const long offset, int* err)
{
    if (fseek(p->port->fh, offset, SEEK_SET) == 0) { return R_OK; }
    *err = errno;
    return R_ERR;
}


static ssize_t file_getdelim(char **lineptr, size_t *n, const int delim, const Cell *port, int* err)
{
    const ssize_t ret = getdelim(lineptr, n, delim, port->port->fh);
    if (ret < 0) {
        if (feof(port->port->fh)) {
            return R_EOF;
        }
        /* An actual error. */
        *err = errno;
        return R_ERR;
    }
    return ret;
}


static void file_close(Cell* p)
{
    if (p->is_open) {
        fflush(p->port->fh);
        fclose(p->port->fh);
        p->is_open = 0;
    }
}


ssize_t memory_write(const void* buf, const size_t len, const Cell* p, int* err)
{
    *err = 0;
    sb_append_data(p->port->data, buf, len);
    p->port->index += len;
    return (int)len;
}


static ssize_t memory_read(void* buf, const size_t len, const Cell* p, int* err)
{
    *err = 0;
    /* Use void* buf as char* buf. */
    char* dest = buf;
    /* Check for EOF-type situation. */
    const size_t bytes_in_store = p->port->data->length - p->port->index;

    if (bytes_in_store < len) {
        /* If no bytes to read, return EOF now. */
        if (bytes_in_store == 0) {
            return R_EOF;
        }
        /* Otherwise, return what is left, and update index to the end of the buffer. */
        memcpy(dest, p->port->data->buffer + p->port->index, bytes_in_store);
        p->port->index = p->port->data->length;
        return (int)bytes_in_store;
    }

    /* There is enough data in the buffer to pull the full read. */
    memcpy(dest, p->port->data->buffer + p->port->index, len);
    p->port->index += len;
    return (int)len;
}


static long memory_tell(const Cell* p, int* err)
{
    *err = 0;
    return p->port->index;
}


static int memory_seek(const Cell* p, const long offset, int* err)
{
    *err = 0;
    p->port->index = offset;
    return R_OK;
}


static ssize_t memory_getdelim(char **lineptr, size_t *n, const int delim, const Cell* p, int *err)
{
    if (p->port->index >= p->port->data->length) { return R_EOF; }

    const size_t start = p->port->index;
    size_t i = start;

    while (i < p->port->data->length && p->port->data->buffer[i] != (char)delim) { i++; }

    size_t len = i - start;
    if (i < p->port->data->length) { len++; } /* Include delimiter. */

    if (*lineptr == NULL || *n < len + 1) {
        char *tmp = realloc(*lineptr, len + 1);
        if (!tmp) {
            *err = errno;
            return R_ERR;
        }
        *lineptr = tmp;
        *n = len + 1;
    }

    memcpy(*lineptr, p->port->data->buffer + start, len);
    (*lineptr)[len] = '\0';

    p->port->index += len;
    return (ssize_t)len;
}


static void memory_close(Cell* p)
{
    if (p->is_open) { p->is_open = 0; }
}


/* The PortInterface VTables map generic operations to
 * specific functions for the builtin I/O procedures. */

/* A port with file backing store. */
const PortInterface FileVTable = {
    .write    = file_write,
    .read     = file_read,
    .tell     = file_tell,
    .seek     = file_seek,
    .getdelim = file_getdelim,
    .close    = file_close,
};

/* A port with in-memory backing store. */
const PortInterface MemoryVTable = {
    .write    = memory_write,
    .read     = memory_read,
    .tell     = memory_tell,
    .seek     = memory_seek,
    .getdelim = memory_getdelim,
    .close    = memory_close,
};

