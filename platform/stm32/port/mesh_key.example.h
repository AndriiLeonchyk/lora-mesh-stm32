/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Andrii Leonchyk */
#ifndef MESH_KEY_EXAMPLE_H
#define MESH_KEY_EXAMPLE_H

/* EXAMPLE network key - public, for tests only.
 *
 * For a real network, copy this file to mesh_key.h (same folder), put a
 * random 16-byte key there and flash the same key into every node.
 * mesh_key.h is listed in .gitignore and must never be committed.
 * A random key, in PowerShell:
 *   -join ((1..16) | ForEach-Object { '0x{0:X2}, ' -f (Get-Random -Max 256) })
 */
#define MESH_NETWORK_KEY { \
    0x6C, 0x6F, 0x72, 0x61, 0x2D, 0x6D, 0x65, 0x73, \
    0x68, 0x2D, 0x65, 0x78, 0x61, 0x6D, 0x70, 0x6C  \
}

#define MESH_KEY_IS_EXAMPLE 1

#endif /* MESH_KEY_EXAMPLE_H */
