/*
* 'src/ports.h'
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

#ifndef COZENAGE_PORT_IO_H
#define COZENAGE_PORT_IO_H

#include "cell.h"

#define R_EOF (-1)
#define R_ERR (-2)
#define R_OK 0
#define UTF8_MAX_LEN 4

ssize_t port_read_char(const Cell* p, UChar32* out_char, int* err);
ssize_t memory_write(const void* buf, size_t len, const Cell* p, int* err);

/* Declare lookup tables for port back ends. */
extern const PortInterface FileVTable;
extern const PortInterface MemoryVTable;

#endif //COZENAGE_PORT_IO_H
