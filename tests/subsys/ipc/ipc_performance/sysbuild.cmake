#
# Copyright (c) 2026 Nordic Semiconductor ASA
#
# SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
#

# Enables ipc0, IPC shared RAM, VEVIF mailboxes, and FLPR partitioning on nRF54L.
set(ipc_performance_SNIPPET nordic-flpr CACHE STRING "" FORCE)

add_dependencies(ipc_performance remote)
sysbuild_add_dependencies(FLASH ipc_performance remote)