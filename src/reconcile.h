#pragma once

#include "db.h"
#include <stdbool.h>

/* 一轮 reconcile 内共用的探测结果（默认 URL 的节点只探测一次）。
 * 不透明结构，NULL 表示单独探测（单节点调用）。 */
struct round_ip;

int tumgrd_reconcile_one(struct tumgrd_db *db, const struct tumgrd_config *cfg, struct tumgrd_node *node, bool force,
                         struct round_ip *round);

int tumgrd_reconcile_all(struct tumgrd_db *db, const struct tumgrd_config *cfg, bool force);
