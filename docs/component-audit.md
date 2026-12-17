# SHADOWS v3 component audit

The supplied Gen2 graph at 7143cae describes 183 nodes and 250 edges in the previous implementation. We used its ten workspace IDs to trace user actions in the Qt app. The [v3 graph](components.json) has 72 nodes and 139 edges, including the ten cross-references. These counts describe software components and workflows. The mathematical ontology has its own records.

## Standards

Three data integrity findings were fixed. The most consequential was overwriting a receipt while leaving the older output in the graph.

| Finding | Repair | Regression evidence |
| --- | --- | --- |
| A newer evaluation could replace the only receipt for a source and lane | Keep an immutable packet per output ID. Generation and interactive replay share a transactional tree writer. | Delete the latest tree entry, reopen, and read the original receipt and generation evidence. |
| A cell hit could display another word associated with the output | Recover each matching word, cell and ordered rank. Both Pascal selection controls use the same prefix key. | Unrank results for surface and execution histories and follow the ID into Ontology. |
| Attaching the archive later could leave a catalog node out of cell search | Update its word and rebuild its cell key on attachment. | Start without the archive, save, reconnect and find the operator by cell. |

A live deployment check also found that the long verification cursor could block the worker's startup transaction. The verifier now takes a temporary SQLite backup and releases the live profile before replay. A regression test commits a concurrent write during replay.

## Spec

Four workflow gaps were fixed. These overlap with the integrity findings above. The largest loss was the inability to inspect an earlier output after recalculation.

| Workflow | Result |
| --- | --- |
| Historical output → Ontology | Preview the saved receipt by ID without rerunning today's evaluator. |
| Inverse → Mapped | Catalog and proof hits carry a drawable word. The walkthrough checks all 597 proof bindings. |
| Pascal → Inverse → Ontology | Preserve the selected projection in the address selector and let the user search it again. |
| Nested result → Four lanes → Calculator | Preview leaves the draft and saved graph intact. Use result commits the selected lane and produces a retrievable output ID. |

[Qt walkthrough image](address-handoff.png) shows a draft alongside a linked π output in the test profile. The test profile includes extra walkthrough calculations.

## Workspace crosswalk

| Gen2 workspace | Current route |
| --- | --- |
| Workbench | Calculator and Four lanes |
| Ontology Explorer | Ontology focus, links, projection and saved receipt |
| Pascal Universe | Pascal 3D, selectable prefixes, ordered words and cells |
| Mapped Universe | Mapped flows and inverse matches |
| Calculation Ledger | Local history and output browser |
| Prefix & Equivalence | Prefix lookup and shared-cell candidates. A shared cell does not establish algebraic equivalence. |
| DTBR Construction | Inspect events and primitive histories |
| Verification | Round-trip status, generated evidence and offline audit |
| Runtime Telemetry | Device and inverse status |
| Archive & Sessions | Archive search, persistent receipts and draft |

The last column describes available functions. V3 has no separate legacy session manager, telemetry timeline, general equivalence prover or verification workspace.

## Evidence and limits

On the backed-up profile, 5,828 of 5,832 local output IDs still had usable receipts. Four historical lanes of exp(i()*pi()) were reconstructed with the d7e333d C′ kernel. The recovery matched output IDs, stored values, term labels, surface keys, execution words, directed operand ports and output edges. The records carry a reconstruction label. Their original serialized bytes were unavailable. All 5,832 local outputs now have receipts. Together with 597 imported bindings this gives 6,429 outputs at migration. A proof binding records an address and does not settle its mathematical statement.

The generated subset contains 5,800 outputs and 45,072 term occurrences. The verifier checks tree recovery, ordered input edges, output edges, surface and execution inverses, and primitive segments. This scope excludes unmaterialized constructions and unrelated snapshot nodes.

Run `python tests/test_components.py` to refresh the graph and `bin/test` to exercise it. The graph extracts Python imports and literal command routes, with source anchors for native binaries, resources and legacy workflows. All 16 commands have request, dispatch and response evidence. Static checks cannot establish payload correctness. The connection tests and Qt walkthrough exercise that separately.
