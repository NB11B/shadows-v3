"""Project replay receipts onto a directed graph scoped to one calculation."""

import hashlib
import json

from engine import MAP, address

CATALOG = {o["operator"]: o["entity"] for o in MAP["operators"]}


def construction(row):
    from values import decorate

    decorate(row)
    nodes = row["nodes"]
    segments = {s["node"]: s for s in row.get("segments", [])}
    identity = [row.get(k) for k in ("source", "lane", "x", "y", "word", "mode", "raw")]
    key = hashlib.sha256(json.dumps(identity).encode()).hexdigest()
    # Exact arithmetic emits a postorder traversal. Pop complete subtrees only.
    stack = []
    parents = {}
    for i, term in enumerate(nodes):
        if segments:
            children = segments[i]["children"] if i in segments else []
        else:
            children = []
            while stack and nodes[stack[-1]]["depth"] > term["depth"]:
                children.append(stack.pop())
            children.reverse()
            stack.append(i)
        for port, child in enumerate(children, 1):
            if child in parents or not 0 <= child < i:
                raise ValueError("Invalid operand occurrence")
            parents[child] = (i, port)
    links = []
    for i, term in enumerate(nodes):
        root = i == len(nodes) - 1
        parent, port = (None, None) if root else parents[i]
        edge = (
            "Output"
            if root
            else f"→ #{parent + 1} {nodes[parent]['name']} · input {port}"
        )
        word = term["word"]
        if row.get("operator"):
            word = row["live"]["word"] if root else segments.get(i, {}).get("frame")
        elif root:
            word = row["word"]
        item = dict(
            entity=f"local:{key}:{i}",
            occurrence=i,
            parent=parent,
            port=port,
            group="Output" if root else f"Input {port}",
            edge=edge,
            value=term["value"],
            label=f"#{i + 1}   {term['source']}   {edge}   ·   {term['display']}",
        )
        if word:
            item["word"] = word
            item["cell"], item["rank"] = address(word)
            if row.get("operator"):
                item["catalog"] = CATALOG[term["name"]]
        else:
            item["label"] += "   ·   literal"
        links.append(item)
    return links
