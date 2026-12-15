/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include <cstdint>

/* Allocator -> runtime owner hooks.
 *
 * PS4RamHeap is also compiled by the host allocator test, where the runtime
 * is not linked.  The heap therefore keeps no-op hooks by default and the
 * runtime installs the real implementation once, before add-ons allocate.
 * The hooks must not allocate or log from the heap lock. */

using PS4OwnerIndexFn = int (*)();
using PS4OwnerAdmitFn = int (*)(int owner, uint64_t bytes, int* softHit);
using PS4OwnerAccountFn = void (*)(int owner, int64_t bytes);

void PS4OwnerHooksInstall(PS4OwnerIndexFn index, PS4OwnerAdmitFn admit, PS4OwnerAccountFn account);
