#pragma once

#include "db.h"
#include <stdbool.h>
#include <stddef.h>

/* 一轮 reconcile 内共用的公网地址：默认 URL 的节点只探测一次。自动模式（ip_version
 * 为空）单独占一槽 —— 它可能取到 v6 地址，不能和显式 ipv4 的节点共用，否则先跑的
 * 自动节点会把 v6 地址塞给后面的 v4 节点。自定义 ip_check_url 的节点各自探测。 */
struct round_ip {
  char ip[3][64];
  int  state[3]; /* 0 = 还没探测过，1 = 有结果，-1 = 探测失败 */
};

int tumgrd_reconcile_one(struct tumgrd_db *db, const struct tumgrd_config *cfg, struct tumgrd_node *node, bool force,
                         struct round_ip *round);

/* 一次性跑完一轮里所有节点（同步，用于单测和 refresh -all） */
int tumgrd_reconcile_all(struct tumgrd_db *db, const struct tumgrd_config *cfg, bool force);

/*
 * 分批执行的一轮 reconcile：一次只跑一个节点，中间把控制权还给事件循环，
 * 这样慢 helper 只拖住当前节点，ubus 请求还能照常处理。
 */
struct tumgrd_reconcile_round {
  struct tumgrd_node *nodes;
  size_t              count;
  size_t              index;
  struct round_ip     probe;
  int                 failed; /* 已经失败的节点数 */
  bool                force;
};

/* 载入当前节点列表（会先释放 round 里残留的上一轮）。返回 0 成功，-1 出错 */
int tumgrd_reconcile_round_start(struct tumgrd_db *db, struct tumgrd_reconcile_round *round, bool force);
/* 跑下一个节点：还有节点没跑返回 1，这一轮跑完返回 0 */
int  tumgrd_reconcile_round_step(struct tumgrd_db *db, const struct tumgrd_config *cfg, struct tumgrd_reconcile_round *round);
void tumgrd_reconcile_round_free(struct tumgrd_reconcile_round *round);
