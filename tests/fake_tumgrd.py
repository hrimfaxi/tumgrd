#!/usr/bin/env python3
"""假 ubus / jsonfilter，供 tests/test_tumgr_status.sh 使用。

按 argv[0] 的 basename 分派：
  ubus        —— 打印 $TUMGRD_FAKE_STATUS 指向的 JSON（只模拟 `call tumgrd status`）
  jsonfilter  —— 从 stdin 读 JSON，支持 tumgr 用到的表达式与 -e / -t：
                 @.nodes[*].<field>、@.nodes[<n>].<field> 与顶层 @.<field>

jsonfilter 的退出码照真机核对（OpenWrt 25.12.6）：
  单个表达式匹配到部分节点 → 0（例如 @.nodes[*].a 里有节点没有 a）
  任一表达式完全无匹配     → 1（即使别的表达式有输出）
  索引越界 / 完全无匹配    → 1
字段缺失时该表达式不输出任何行。
"""

import json
import os
import re
import sys

role = os.path.basename(sys.argv[0])

log_path = os.environ.get("TUMGRD_FAKE_LOG")
if log_path:
    with open(log_path, "a", encoding="utf-8") as log:
        log.write(role + "\n")

if role == "ubus":
    with open(os.environ["TUMGRD_FAKE_STATUS"], encoding="utf-8") as handle:
        document = json.load(handle)
    json.dump(document, sys.stdout, ensure_ascii=False)
    sys.stdout.write("\n")
    sys.exit(0)

queries = []
args = sys.argv[1:]
index = 0
while index < len(args):
    if args[index] in ("-e", "-t") and index + 1 < len(args):
        queries.append((args[index], args[index + 1]))
        index += 2
    else:
        index += 1


def json_type(value):
    """jsonfilter -t 的类型名（真机上整数是 int，不是 integer）"""
    if isinstance(value, bool):
        return "boolean"
    if isinstance(value, int):
        return "int"
    if isinstance(value, float):
        return "double"
    if isinstance(value, str):
        return "string"
    if isinstance(value, list):
        return "array"
    if isinstance(value, dict):
        return "object"
    return "unknown"


def emit(mode, value):
    if mode == "-t":
        print(json_type(value))
    elif isinstance(value, str):
        print(value)
    else:
        print(json.dumps(value))


document = json.load(sys.stdin)
nodes = document.get("nodes", [])
any_expression_missed = False

for mode, expression in queries:
    hits = 0

    top = re.fullmatch(r"@\.(\w+)", expression)
    wildcard = re.fullmatch(r"@\.nodes\[\*\]\.(\w+)", expression)
    if top:
        # 真机上字段为 null 时表达式不命中（exit 1），这里保持一致
        if top.group(1) in document and document[top.group(1)] is not None:
            emit(mode, document[top.group(1)])
            hits += 1
    elif wildcard:
        for node in nodes:
            if wildcard.group(1) in node:
                print(node[wildcard.group(1)])
                hits += 1
    else:
        single = re.fullmatch(r"@\.nodes\[(\d+)\]\.(\w+)", expression)
        if not single:
            sys.stderr.write("fake jsonfilter: unsupported expression: %s\n" % expression)
            sys.exit(2)
        node_index, field = int(single.group(1)), single.group(2)
        if node_index < len(nodes) and field in nodes[node_index]:
            emit(mode, nodes[node_index][field])
            hits += 1

    if hits == 0:
        any_expression_missed = True

sys.exit(1 if any_expression_missed else 0)
