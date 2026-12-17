# SHADOWS v3

Explore a calculation as a path through the Pascal tetrahedron. Enter an expression, compare its four mathematical representations, then follow its ordered primitive history back through inverse search.

![SHADOWS calculator](docs/calculator.png)

## Quick start on Omarchy or Arch Linux

For Linux x86-64 with Qt 6 and Python 3.12 or later. The app runs locally. Start with a CPU build from a fresh clone.

```sh
sudo pacman -S --needed git base-devel qt6-base qt6-declarative python python-numpy sqlite desktop-file-utils
git clone https://github.com/NB11B/shadows-v3.git
cd shadows-v3
SHADOWS_CUDA_ARCH=off bin/build
bin/run
```

After building, run `bin/install` to install a launcher under your user account. Try `1/2 + 1/5`, open Pascal 3D and search for `7/10` in Inverse.

For NVIDIA acceleration, install a compatible CUDA toolkit and driver, then run `SHADOWS_CUDA_ARCH=sm_120 bin/build` with the target appropriate for your GPU. Run `bin/install` again to update the installed copy. The off setting skips compilation and leaves previously built CUDA binaries intact.

## Included in this repository

| Component | Source |
|---|---|
| C′ compiler, embedded runtime and DTBR library | [vendor/cprime](vendor/cprime) |
| C′ analytic core | [shadows_analytic_core.cprime](data/shadows_analytic_core.cprime) |
| CUDA inverse and long-inverse verification, wire sweep and incidence atlas | [vendor](vendor) |
| Modified constructive JEPA and candidate ranking | [model](backend/shadows_jepa) and [predictor](backend/predictor.py) |
| Calculator, operator lanes, inverse, ontology and tetrahedron | [backend](backend) and [Qt Quick](src) |
| Operator map, study examples and tests | [data](data) and [tests](tests) |

The calculator, local graph, lane evaluation and inverse search work without a separate checkout or model download. The multi-million-record research archive and personal calculation databases are excluded. Whole-graph archive examples and historical verification counts below require the matching external snapshots. CUDA is optional for ordinary calculations and required for GPU cell sweeps.

[Full inverse audit](docs/inverse-coverage.md) covers the 1,368 two-call combinations in all four lanes and the complete canonical archive. Try `arcsin(pi())` for a complex continuation and `arctan(i())` for a reversible construction with an undefined numeric result.

## Walkthrough

1. Calculate `1/5 + (1/2 × 1)`. Select the multiplication row and inspect its operands in postorder. The reference is 7/10. Signed execution lists 17 events with seed ports 0, 0 and 2. The surface and execution words differ.
2. Open **Four lanes**. Choose any of 36 operators, switch representations, and invert a surface or a call frame. Edit the x and y ports. C′ evaluates all four programs together. Recover input proposes a principal input for a target z while retaining y. Inverse lists saved bindings. Use result commits the selected form to Calculator.
3. Open **Pascal 3D**. Drag to rotate, scroll to zoom, scrub the prefix and switch between ordered addresses and cells. The colored cloud is a bounded guide. The highlighted trace uses the selected history. Detach opens a second window. Pin freezes the displayed word.
4. Open **Inverse**. Search `7/10`, a DTBR word, `4,1,8,4#6019114` or a proof ID. Local and study records may share a word. Adjust u to compare the three archived functions while keeping the original value. **Solve** ranks bounded exact proposals. Select a row to preview and explicitly save a candidate. **Sweep cell** runs the original CUDA enumerator. Enter `4,1,8,4` to reproduce the 5,700 valid wires.
5. **Ontology** follows the active calculation, preview and lane. Calculate again on this tab to follow the next expression while previous constructions remain in the graph. Each term has an occurrence number and an ordered input relationship. Select a term, then **Map links** or **View in Pascal 3D**. For nested calls, the output shows the whole execution and child operators show individual call frames. A literal input has no independent call frame. Exact arithmetic uses subtree surfaces. Local occurrences retain their own identities even when two frames coincide. For nested results **Find constructions** searches saved values, including the displayed complex approximation. This lookup cannot establish a unique mathematical inverse.

   **Browse outputs** lists imported proof bindings and calculator outputs. **Proof events** filters to the imported proof records. Selecting a proof loads its neighbors from the optional external snapshot. You can also enter a node ID and press **Expand**. **Back** restores the prior selection and **Follow calculation** returns directly to the live construction. Use **Graph node** to follow the persisted output to its producing term, inputs, operator and available archive references. A bound output event records a graph relationship. Its mathematical statement can have a different evidence status.

6. **Mapped** draws curves from the four lane formulas, ontology neighbors, spatial records or inverse results onto Pascal geometry. Select an endpoint again to cycle through coincident paths. Open node expands an entity in Ontology. **Map links** then shows its neighborhood. **Trace in Pascal** focuses the exact projected word. **Whole graph** indexes all 4,226,230 nodes and 4,561,662 directed edges. Paste a canonical ID such as `proof:proposition:2_1` or `e:proof:proposition:2_1:produces` and click Locate. Choose a block class, occurrence and port for reverse navigation. The separate spatial archive loads all 8,357 records together. Inverse mapping draws all returned candidates.

### Growing the graph

The immutable snapshot contains 4,226,230 canonical nodes and 4,561,662 directed edges. The calculator extends it with indexed SQLite nodes, directed edges and inverse keys in the user profile. The worker reads both stores together. The Whole graph view adds the new address groups to the canonical block classes. A shared projection is an address match and carries no claim of mathematical equivalence.

The separate [construction index](docs/construction-map.md) exposes 2,897,968 archive readings in Ontology, Whole graph and Inverse. Its counts are independent of the writable ledger.

The 597 original outputs are the imported proof-to-declaration bindings. Their evidence stays attached to those records. Each new exact calculation or accepted candidate adds one output. Each four-lane replay adds one output per distinct lane. The identity includes the source, lane, bound ports, surface, mode and raw result, so a changed numerical result can coexist with an older evaluation. Repeating an identical replay reuses the same nodes. Failed requests, unaccepted solver proposals and read-only previews do not add output bindings. Each successful replay saves its nodes, input ports, operator links, output and inverse keys in the same transaction as its receipt. Existing receipts are imported on startup.

All 36 catalog IDs use the archive's construction crosswalk when available. Scoped references to mathematical declarations are traversable in both directions for the operator names matched in the source crosswalk. Other terms retain their catalog and execution links without inferring a theorem. **Whole graph** includes the active catalog anchors. The separate spatial archive remains searchable by address.

In **Pascal 3D**, click a point or scrub to a prefix and choose **Inverse at point**. Ordered mode searches the exact word. Cell mode searches every indexed binding at those four counts, across ranks. In **Inverse**, type a DTBR word, a zero-based address such as `2,0,1,2#0`, or `cell:2,0,1,2`. A matching canonical frame opens its block class with occurrence and port controls. Use **Open node** to enter a stored construction.

The calculator displays the fraction first and a decimal rendering in parentheses. Exact rational results stay exact. π and e retain their symbolic names. The C′ kernels refine their enclosures at degree 24 before the existing 12-place quantization. The displayed fraction is the computed approximation to an irrational constant. Different lane formulas can round differently. Editable expressions retain the text entered by the user.

![Graph incidence and reverse lookup](docs/whole.png)

![Mapped universe](docs/mapped.png)

## Enter an operator

Use one call with rational ports such as `sin(1/2)`, `log(2,8)`, `arcosh(3/2)` or `pow(2,3)`. Port fields accept integers, decimals and fractions. Named calls run all four representations. The original arithmetic editor still accepts nested expressions such as `(1/2+3)*4`. Combine the operators with parentheses, rational literals, unary signs, +, −, ×, / and ^. Try `sin(avg(sqr(1/2),sqrt(1/4)))` or `exp(i()*pi())`. Enter `sin(x)+cos(y)` and edit the x and y bindings in Four lanes. Use **Project** to evaluate a nested expression at the selected class depth, then **Matrix** to step through the retained generations. A selected occurrence is numbered in postorder. A source lookup uses the concrete bound expression.

![Recursive class matrix](docs/classes.png)

The factorial selector applies to ordered class refinement on the current expression. A fixed partition gives the class assignment at all larger depths. This is separate from the number of primitive events in the expression. Large expressions incur quadratic storage per generation and cubic work per refinement. The UI supports N from 0 through 1,000. The parser has no fixed nesting depth. Feasibility depends on memory, numeric range, C′ execution time and the valid domain of each intermediate operation. Complex intermediates are supported for a subset of the real catalogue. A failed check returns an error. **Recover input** solves a single catalogue operator. Use the stored inverse search for complete nested constructions.

| Arity | Names |
| --- | --- |
| Constants | one(), neg1(), two(), pi(), e(), i() |
| One input | x, y, exp, ln, inv, half, minus, sqrt, sqr, sigma, sin, cos, tan, arcsin, arccos, arctan, sinh, cosh, tanh, arsinh, arcosh, artanh |
| Two inputs | add, sub, mul, div, log, pow, avg, hypot |

The four programs share the catalog domain displayed in the lane editor. For example, log takes the base first. Analytic values marked ≈ are numerical approximations. A real inverse can be nonunique, and the target field searches for a rational approximation on the chosen branch. Hypot uses the nonnegative branch. Constants check their target without recovering a variable. Look up the saved word to explore alternative histories. The Δ value measures JEPA latent prediction distance, not a mathematical error bound.

![Four programs](docs/lanes.png)

![Pascal view](docs/pascal.png)

## Build and test

Use Qt 6 base and declarative with Quick Controls Material, qmake6, make, GCC and binutils, Python 3.12+ with NumPy and SQLite JSON support, and desktop-file-utils. The desktop worker uses /usr/bin/python. On Wayland install the matching Qt Wayland plugin. C′ needs the native linker and executable temporary storage at runtime. If nvcc is available, the build also compiles four CUDA 13 binaries targeting sm_120. Tested on an RTX 5070 Laptop GPU. CPU rank inversion works without CUDA. Cell sweep requires CUDA.

```sh
bin/build
bin/test
SHADOWS_TEST_GPU=1 bin/test
PYTHONPATH=backend OPENBLAS_NUM_THREADS=1 SHADOWS_TEST_GPU=1 python tests/qualify.py > build/qualification.json
SHADOWS_GRAPH=../SHADOWS.sqlite3 PYTHONPATH=backend python tests/verify_incidence.py
SHADOWS_GRAPH=../SHADOWS.sqlite3 PYTHONPATH=backend OPENBLAS_NUM_THREADS=1 SHADOWS_TEST_GPU=1 python tests/qualify_nested.py
bin/install
```

The test command builds, runs unit tests and exercises the native calculator, inverse, lane, ontology, Pascal and mapped screens with an isolated temporary user profile. Screenshots land in the ignored build directory. The GPU variant also requires the reference cell sweep. External data tests skip without SHADOWS_GRAPH. For linting run `ruff check backend tests`. The hand-written Python and QML are formatted with Ruff and qmlformat. The original JEPA source slice is retained separately.

| Shortcut | Action |
|---|---|
| Enter in editor or Ctrl+Enter | Calculate |
| Ctrl+F | Focus inverse search |
| Escape | Cancel work or return to the reference |
| Ctrl+Z and Ctrl+Shift+Z | Undo and redo text edits |
| Tab and Shift+Tab | Navigate controls |

## Data and limits

The Git repository includes the lane and output map and the 36-wire study. The user-local installer installs runtime files in the local lib/shadows-v3 subtree and records a path to the optional neighboring SHADOWS.sqlite3 when present. Point SHADOWS_GRAPH to a different compatible archive to override it. Archive arithmetic also needs Semantics/packets.sqlite3 beside the graph. The optional spatial and incidence overlays use Semantics/spatial.sqlite3 and Closure/incidence.sqlite3 under that same snapshot directory. All open read-only. No graph data is duplicated in the source tree. The graph inspector reads all incident relationships. Whole graph requires the matching incidence overlay. With Constructions.sqlite3 and its matching Semantics files, readings are paged in groups of 100 through the entire result set. The legacy packet fallback shows up to 100 arithmetic records from the first 2,000 exact matches. The local index returns up to 100 records per query.

Local receipts persist in the Qt application data directory under SHADOWS/shadows-v3. Successful calculations save automatically. Proposals require Save & load. A draft restores the last accepted arithmetic expression. Editing a draft does not change the displayed result until calculation succeeds. Arithmetic history uses the surface spelling as identity. Lane receipts are indexed separately by operator, representation and both rational bindings. All four successful lane results are stored together. The 270 ms input debounce coalesces edits. Processing time depends on the native compiler and GPU availability. Multiple inputs can lower to the same spelling. The pin retains the word for the lifetime of the window. There is no document synchronization service.

Named ports accept absolute values up to 1,000 and denominators up to 1,000,000 subject to the common domain, the analytic kernel and numerical agreement. The original bounded arithmetic path accepts inputs limited to 256 characters, literal integers 0–256, bounded AST size and surface length 512. Zero and unary minus lower through subtraction. Signed replay has a separate size guard of 12,000 recipe bytes and 2,048 units. A guard preserves the exact surface result and marks the history unavailable. Interactive GPU inverse checking covers words through 118 symbols. The offline construction verifier supports 320 symbols. Longer words use CPU arbitrary precision. Sweep supports depth through 32 with at most 20 million orderings. It lists arithmetic readings, which can differ in number from all valid grammar wires.

![Inverse search](docs/inverse.png)

See [engineering notes](docs/engineering.md) for ownership, model scope and provenance. See the [MIT license](LICENSE) and [Omacut attribution](docs/Omacut-LICENSE.txt).

### Generate constructions without using the calculator

Run `bin/populate` from the source checkout with a working C′ build and CUDA device. It uses the Qt profile by default. Set `--profile` to a scratch directory for a separate run. The default indices are 30, 60 and 90. Use `--indices 30 60 90` to select them explicitly. The worker pool defaults to eight processes. Use a fresh `--stage` file when changing kernels or model configuration. Reusing the same staging file resumes prior computations, and `--retry` rechecks refused jobs. The generated report records refusals and the scope of the run. The original snapshot remains read-only.

In **Ontology**, select **generated**. In **Inverse**, search `generated:90`, `generated:sin`, `generated:chain` or `generated:pair`. Select an output to see its class counts and projection. **Replay** evaluates its stored expression again. **Inverse at address** returns all matching bindings. A shared frame can have many valid preimages.

The generator takes one concrete seed per elementary operator. It tries each operator as a child in each available operand position, keeping the other port bound. For inputs outside the shared real domain, it checks a principal continuation or an explicit singularity guard and also tries alternate real bindings. Deep chains begin with each of the 36 seeds and extend through a bounded set of analytic continuations. The modified JEPA scores candidate two-call surfaces across the four lanes and ranks completed histories. Its scores never certify an inverse. C′ evaluates the bound calls and the independent numerical reference checks lane agreement.

The N! parameter selects the refinement horizon for the ordered pair partition of each construction. Every round retains the old color. Once refinement leaves the number of classes unchanged or every pair is a singleton, subsequent iterations preserve the partition. The generator checks stabilization by the smallest requested horizon. The same partition therefore holds at every requested larger horizon. Materialized chain lengths are N operator calls, with DTBR event counts recorded separately. This finite generation strategy does not enumerate all expressions of factorial length.

Generated outputs are published in one transaction after the four-lane checks. The GPU inverts each segment surface and frame and checks consecutive blocks of up to 118 symbols for the composite words. Arbitrary-precision CPU unranking verifies each entire composite word. An independent decoder recovers the bound tree and compares primitive sites and endpoints to the event stream. The inverse identifies a construction using its retained history and occurrence information. It cannot infer a unique equation from a value alone.

To audit a published database, run `PYTHONPATH=backend python tests/audit_generation.py /path/to/receipts.db`. This checks every generated output, ordered operand edge, producing term, frame and inverse key. The qualification run is recorded in [the batch report](docs/generation-audit.json). Its before and after counts refer to an empty staging profile. The batch keeps alternate real-domain bindings alongside primary inputs. Publication requires complete coverage and no refusals.

## Component audit

See the [workflow audit](docs/component-audit.md) and [machine-readable component graph](docs/components.json). Regenerate the graph with `python tests/test_components.py` after changing source anchors. In Ontology, choose a linked address and use **Preview receipt** to inspect a retained result. Nested inverse previews preserve the calculator draft until **Use result**. The generation verifier uses a temporary SQLite snapshot, so allow free space for one profile copy.
