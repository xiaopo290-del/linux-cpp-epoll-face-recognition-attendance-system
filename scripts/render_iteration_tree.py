#!/usr/bin/env python3
"""Build the Mermaid timeline and milestone notes in README.md. Python 3.9+."""
import argparse
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
START = "<!-- ITERATION_TREE_START -->"
END = "<!-- ITERATION_TREE_END -->"


def render(nodes):
    if not isinstance(nodes, list) or not nodes:
        raise ValueError("Expected at least one milestone")
    graph = ["```mermaid", "flowchart TB",
             "    classDef stage fill:#10283D,stroke:#46CEFF,color:#DFF7FF,stroke-width:2px",
             "    classDef latest fill:#093936,stroke:#55F1BD,color:#EEFFFA,stroke-width:3px",
             "    classDef gain fill:#122D35,stroke:#38968B,color:#AEF5DD",
             "    classDef risk fill:#271D3D,stroke:#9070CB,color:#E6D6FF"]
    notes = []
    previous = None
    for i, entry in enumerate(nodes, 1):
        for key in ("id", "label", "gain", "risk", "title", "change", "benefit", "limit"):
            text = entry.get(key)
            if not isinstance(text, str) or not text.strip() or len(text.splitlines()) != 1:
                raise ValueError(f"Invalid {key} at milestone {i}")
            if key in ("label", "gain", "risk") and re.search(r'["<>\\#]', text):
                raise ValueError(f"Use plain text for {key} at milestone {i}")
        version = entry["id"]
        if not re.fullmatch(r"v[0-9]+[.][0-9]+", version):
            raise ValueError(f"Use vMAJOR.MINOR at milestone {i}")
        number = tuple(map(int, version[1:].split(".")))
        if previous is not None and previous >= number:
            raise ValueError("Version numbers must increase")
        previous = number
        style = "latest" if i == len(nodes) else "stage"
        graph.extend([
            f'    subgraph S{i}[" "]',
            '        direction LR',
            f'        G{i}["GAIN<br/>{entry["gain"]}"]:::gain -.- V{i}(["{version}<br/>{entry["label"]}"]):::{style} -.- R{i}["LIMIT<br/>{entry["risk"]}"]:::risk',
            '    end',
            f'    style S{i} fill:#0B1425,stroke:#284966,stroke-width:1px',
        ])
        notes.extend([f'### {version} · {entry["title"]}', ''])
        for key in ("change", "benefit", "limit"):
            notes.append(f'- **{key.title()}** — {entry[key]}')
        notes.append('')
    if len(nodes) > 1:
        graph.append('    ' + ' --> '.join(f'S{i}' for i in range(1, len(nodes)+1)))
        spine = ','.join(str(i) for i in range(2 * len(nodes), 3 * len(nodes) - 1))
        graph.append(f'    linkStyle {spine} stroke:#299DC9,stroke-width:3px')
    graph.append('    linkStyle default stroke:#5487A8,stroke-width:2px')
    graph.extend(['```', ''])
    return '\n'.join([START, *graph, *notes, END])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="Fail if the README needs an update")
    args = parser.parse_args()
    data = json.loads((ROOT / "docs/iteration-tree.json").read_text(encoding="utf8"))
    path = ROOT / "README.md"
    original = path.read_text(encoding="utf8")
    if original.count(START) != 1 or original.count(END) != 1 or original.index(START) > original.index(END):
        raise SystemExit("Expected one ordered pair of iteration markers")
    output = original.split(START)[0] + render(data["nodes"]) + original.split(END)[1]
    if original != output:
        if args.check:
            raise SystemExit("README is stale. Run python3 scripts/render_iteration_tree.py")
        path.write_bytes(output.encode("utf8"))
    print(f"README matches {len(data['nodes'])} milestones through {data['nodes'][-1]['id']}")


if __name__ == "__main__":
    main()
