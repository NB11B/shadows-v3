# From a mathematical reading to its Pascal address

The previous 6,848 counted 6,251 local outputs and 597 imported proof bindings in one profile. The 4,226,230 ontology nodes include 3,762,712 source records, 322,231 source references and 132,851 source resources. A node can describe a document, a reference or an assertion. A single expression can also have several readings. Adding these counts together would double-count overlapping material.

The read-only construction index adds 2,897,968 searchable readings. Of these, 2,875,102 have exact or interval results. The other 22,866 explain why evaluation stopped. All 2,875 published equation IDs have links, with eight alternate interpretations labeled separately.

| Reading | Count | Recorded history | Events |
|---|---:|---|---:|
| Exact | 2,749,951 | Signed primitive execution | 54,014,892 |
| Interval | 125,151 | Ordered calls and certificate reference | 1,126,644 |
| Guard or unresolved | 20,430 | Ordered calls and recorded stop | 204,075 |
| Open input | 2,436 | Ordered calls with unbound ports | 22,812 |

## Follow a construction

In Inverse, search for `math:13940` to find (1/2) + (1/5) = 7/10. Open the reading in Ontology, then choose **Inspect history** and **Inspect events**. The execution word is `TTBDBBDTTTTB`. In Pascal 3D, search back from its address. Use the reading ID and projection to identify that occurrence among matches. Whole graph groups the readings into 6,970 cells. Search `readings:7/10` to explore equivalent results, or `readings:interval` for bounded readings.

## What the inverse establishes

A cell and zero-based rank recover the ordered DTBR word. The word alone loses operand identities, seed signs and bond endpoints. The index retains occurrence IDs and joins the original program, mode, recipe and addressed events. There are 1,220,854 distinct execution or call words. The 26 seed-only readings occupy the root.

For the original sweep the builder reconstructs the program, checks its grammar, regenerates the exact signed streams byte for byte, and verifies signed readouts and reduced values. C′ separately replayed a representative for each of 3,977 distinct signed pairs. The published bridge added 12 further readings from the spatial archive. For non-exact readings, the inverse recovers the call tree. The audit checked 35,390 derivation steps, 59,575 ordered arguments and 17,481 certificate roots. It does not independently prove the interval bounds or supply missing inputs.

The CUDA audit recovered every indexed surface, recipe and execution or call word. See [machine results](construction-audit.json). This verifies addresses and histories within the available archive. It does not establish a unique equation from a numeric result or turn every source record into a mathematical construction.

## Rebuild from matching snapshots

Run from the repository after building SHADOWS. Keep the matching SHADOWS.sqlite3 and Semantics directory together. Use a fresh staging file and preserve any previous index until validation succeeds. The runtime opens the index beside SHADOWS.sqlite3, independently of writable receipts.

```sh
export PYTHONPATH=backend OPENBLAS_NUM_THREADS=1
python tests/build_constructions.py .. build/new-readings.db
python tests/project_readings.py build/new-readings.db ..
python tests/bridge_published.py build/new-readings.db ..
nvcc -O3 -DSHADOWS_LONG -arch=sm_120 vendor/inverse.cu -lsqlite3 -o build/long-inverse
build/long-inverse build/new-readings.db 8545887
```

Select the CUDA architecture for the device. After placing the validated file beside the matching graph as Constructions.sqlite3, run `python tests/audit_library.py ../SHADOWS.sqlite3` and `bin/test`. The source bundle excludes the external databases.
