# SHADOWS v3 inverse verification

## Operator constructions

Every parent, child and input position in the two-call catalog has a retained construction in each of the four lanes. There are 36 children and 38 input positions across the parents, for 1,368 combinations and 5,472 primary lane records. The previous run covered 1,306 combinations. The [regression cases](../tests/continuations.json) identify the 62 gaps.

| Previously missing cases | Combinations | Lane records |
| --- | ---: | ---: |
| Finite results, including complex and endpoint values | 58 | 232 |
| Singular or undefined results | 4 | 16 |
| Total | 62 | 248 |

The four singular inputs are `artanh(one())`, `artanh(neg1())`, `arctan(i())` and `log(one(), 0.75)`. A C′ guard checks the singularity before division or logarithm. Each receipt retains its lane, ordered operand links, DTBR history and explicit domain result. Its numeric field is null. No zero-valued key is added. A singular result cannot be used as a finite intermediate. Use **Find construction** to follow the address back.

For finite continuations, C′ evaluates pairs of rationals using the catalog expression and principal branch corrections. At removable singularities an endpoint identity replaces the undefined intermediate formula. The receipt records the continuation in its segments. A separate Python reference checks each numerical result within 0.000002 times the larger of one and the reference magnitude. Fractions for approximate values describe the retained approximation.

The [generation report](generation-audit.json) includes 36 seeds, 1,368 primary pairs, 39 additional real-domain bindings and 108 chains of 30, 60 or 90 calls. The 1,551 jobs yielded 6,188 finite results and 16 guarded records. The 404 additional records include the 248 missing lane cases and 156 original inputs previously represented only by alternate bindings. The batch checked 727,524 primitive events and 102,123 CUDA inverse inputs. Modified JEPA ranks histories. C′ evaluation, reference comparisons and exact reconstruction determine acceptance.

## Archive

The [archive audit](incidence-audit.json) checks the complete immutable snapshot. The physical address is the ordered frame plus its occurrence within the frame class. An edge also needs its slot. An empty root has no word. The same word can represent many different targets.

| Check | Coverage |
| --- | ---: |
| Unique canonical targets | 4,226,230 |
| Directed edges, with endpoints, type and canonical order | 4,561,662 |
| Reversible blocks including 1,668 empty roots | 4,230,739 |
| CUDA word and directory errors | 0 |

C′ replays every distinct addressed frame from zero to sixteen inputs. The model scores the sixteen nonempty histories once per shared form. CUDA unpacks every block address and independently inverts the app's target and block directory. CPU checks recover each occurrence, check full coverage and compare the edge IDs in canonical order. A negative control swaps two same-arity occurrences in memory. The CUDA check must reject the altered directory.

This establishes reversible graph navigation, including all directed edge slots. A structural address alone does not prove a theorem, reproduce a missing equation or establish a unique input for a many-to-one function. The factorial indices concern stabilized partitions of the tested constructions. Coverage does not extend to every possible input or expression of unbounded length.

## Reproduce

From the repository with the matching snapshot beside it, run the following on a CUDA host. Use a fresh staging path when changing the evaluator.

```sh
bin/test
SHADOWS_GRAPH=../SHADOWS.sqlite3 PYTHONPATH=backend OPENBLAS_NUM_THREADS=1 python tests/verify_incidence.py
bin/populate --profile build/check-profile --stage build/check.db --report build/check.json
PYTHONPATH=backend OPENBLAS_NUM_THREADS=1 python tests/audit_generation.py build/check-profile/receipts.db
```

## Installed profile

The [248 lane results](continuations.json) include the stored output IDs and branch handling for every regression case. All 5,832 previous receipts survived byte-for-byte. The profile grew by 419 output IDs, including 404 additional lane cases and 15 changed numerical versions of existing cases. The [post-publication audit](generated-readback.json) found 6,219 generated receipts, including those 15 historical versions, with 46,299 term occurrences and 5,472 distinct primary pair and lane combinations. Another 32 local calculations bring the total to 6,251 local outputs. The 597 imported proof bindings remain separate.
