# SHADOWS v3

**SHADOWS is a desktop mathematics lab for exploring how an answer was built.** Type a calculation, see its steps as a path through a tetrahedron, then start from a point on that path and search for recorded constructions that match its address.

A first question to try is **what changes when you swap the two numbers in an addition?** The answer stays the same. The order of the work changes. SHADOWS lets you see both facts at once.

![SHADOWS calculator showing an expression and the steps that produced its result](docs/calculator.png)

[Install on Linux](#quick-start-on-omarchy-or-arch-linux) · [Try the first experiment](#first-experiment) · [Explore the four lanes](#four-ways-to-build-a-square) · [User guide](docs/user-guide.md) · [Developer notes](docs/engineering.md)

## Start with 1 + 1

There are three things worth keeping track of even in this tiny calculation.

| Question | Answer | Name in SHADOWS |
|---|---|---|
| What did I ask for? | `1 + 1` | Expression |
| What work did I specify? | Take a first 1 and a second 1, then add them. | Construction |
| What did I get? | `2` | Value |

The two 1s have equal values, but they occupy different positions. You can see why those positions matter by changing the operation to subtraction and trying `3 - 1` and `1 - 3`.

SHADOWS records the structure of the expression as a **tree**. The result sits above the operation's inputs. When you nest an operation inside another one, one branch of the tree gets longer.

```text
      1 + 1                    (1 + 1) × 3
        +                           ×
       / \                         / \
      1   1                       +   3
                                 / \
                                1   1
```

The calculator reads the inputs before the operation that uses them. In the second tree it can compute the sum before multiplying by 3. The interface calls this order **postorder**.

## How a calculation becomes a path

SHADOWS uses a four-letter alphabet, **D, T, B, R**. A sequence of those letters is called a **word**. The app uses words to record several different things. Start with the one labeled **Surface**, which describes the expression you entered.

In the arithmetic [grammar](backend/grammar.py), addition is written `BD` and the integer one is written `B`. The operation comes first in this encoding, followed by its inputs.

```text
Expression       1 + 1
Surface parts    BD  B  B
                 +   1  1
Surface word     BDBB
```

Now read the word from left to right. Start with four counters at zero. Each letter increments its own counter by one. The counters always appear in the order **D, T, B, R**.

| Letters read | D | T | B | R |
|---|---:|---:|---:|---:|
| Start | 0 | 0 | 0 | 0 |
| B | 0 | 0 | 1 | 0 |
| BD | 1 | 0 | 1 | 0 |
| BDB | 1 | 0 | 2 | 0 |
| BDBB | 1 | 0 | 3 | 0 |

Each row is a **cell**. The sequence of rows is a **path**. A partial word such as `BD` is a **prefix**. Scrubbing through prefixes in Pascal 3D lets you retrace the path one letter at a time.

### Why a Pascal tetrahedron?

Imagine taking four steps. If you have only two choices at each step, the counts can be `(4,0)`, `(3,1)`, `(2,2)`, `(1,3)` or `(0,4)`. The number of ways to reach them is **1, 4, 6, 4, 1**. That's a row of Pascal's triangle.

With three choices, the counts at a fixed step form a triangular grid. With four choices, they form a tetrahedral grid. Once you know the step number and three counts, you know the fourth. That is why four counters fit in a three-dimensional view.

The **depth** of a word is its length. At depth *n*, the counts satisfy $d+t+b+r=n$. The number of different words reaching the same cell is the multinomial coefficient

$$
\frac{n!}{d!\,t!\,b!\,r!}.
$$

Here `4!` means `4 × 3 × 2 × 1`, and `0!` is 1. For our cell `(1,0,3,0)`, the formula gives four possible words. You can check by moving the single D through the four positions.

| Rank | Word |
|---:|---|
| 0 | `DBBB` |
| **1** | **`BDBB`** |
| 2 | `BBDB` |
| 3 | `BBBD` |

SHADOWS sorts words using **D before T before B before R** and starts counting at zero. The position in this list is the **rank**. Combining cell and rank gives our first complete surface address, **`1,0,3,0#1`**.

The cell counts all possible letter arrangements. Only some arrangements parse as mathematical expressions. Others may be meaningful in a different encoding. Recovering the word from an address is called **unranking**.

![Pascal 3D view with an ordered path highlighted in the tetrahedron](docs/pascal.png)

## First experiment

After [starting the app](#quick-start-on-omarchy-or-arch-linux), try this with the standard calculator. It works without CUDA or an external archive.

1. Enter `1 + 1` and choose **Calculate**. Open **Pascal 3D**. On the surface view, look for `BDBB`. Move the prefix control and compare the steps with the counter table above.
2. Choose **Show execution**. The word changes to `BBBB`. You are now looking at the work used to produce the result. Choose **Show surface** to return.
3. Calculate `1/2 + 1/5`. Then calculate `1/5 + 1/2`. Both give **7/10** because the same two quantities, five tenths and two tenths, were added.
4. Open **Inverse**. Search for `cell:4,1,5,2`. Look for both calculations. Then search for `4,1,5,2#46204` to narrow the search to the first surface word.

| Calculator input | Value | Surface word | Surface address |
|---|---|---|---|
| `1/2 + 1/5` | 7/10 | `BDRBDBRBTDDB` | `4,1,5,2#46204` |
| `1/5 + 1/2` | 7/10 | `BDRBTDDBRBDB` | `4,1,5,2#46284` |

**What changed?** The paths visit different intermediate cells and arrive at the same final cell. The ranks preserve which route each expression took. Now try a third construction, `1 - 3/10`. Predict whether its value, cell and rank will match before you look.

## What actually happened during execution?

The surface word describes the expression's structure. **Execution** follows the lower-level steps used to build or evaluate it. SHADOWS calls these steps **primitives**. In an addressed execution or call history, the letters have these roles.

| Primitive | What it does |
|---|---|
| **D** | Split a selected endpoint into two branches. |
| **T** | Split a selected endpoint into three branches. |
| **B** | Record a bond involving specified endpoints. |
| **R** | Return from a branch or call frame. |

A surface tag such as `BD` means addition in the arithmetic grammar. Reading that tag as two execution instructions would give the wrong interpretation.

For a small execution you can inspect in full, calculate **`1/2`**. Its surface word is `RBDB`. Its signed execution starts with one positive numerator unit and one positive denominator unit. A single D splits the denominator unit into two. The readout is now one over two. **Inspect events** shows which endpoint was split. If the numerator had been split instead, the same letter D would have produced two over one.

This is why SHADOWS retains a **primitive history** alongside the word. It includes starting units called seeds, their signs, the targets of splits and the endpoints of bonds. A saved **receipt** links the expression, inputs, result and available history. For nested functions, a call history records the operators and their arguments. A call history can survive even when a numerical evaluation stops.

## Four ways to build a square

An **operator** is an instruction such as add, square or take a logarithm. A **lane** is one way to express an operator. Open **Four lanes** and try `sqr(1/2)`. Picture a square whose side is half a unit long. Its area is a quarter of a square unit.

| Lane | Formula for a side x | How to read it |
|---|---|---|
| Abstract / algebraic | `sqr(x)` | Ask for the square directly. |
| Geometric | `x × x` | Multiply width by height. |
| Logarithmic | `exp(2 × ln(x))` | For positive x, doubling its logarithm squares the number when you exponentiate. |
| Recursive / fractal | `4 × sqr(x/2)` | Cut the square into four smaller squares and add their areas. |

For the last lane, each smaller side is 1/4. Each area is 1/16. Four of them give 1/4. The app writes the factor of four as two doublings. In this example, three lanes return the exact fraction `1/4` and the logarithmic lane reports an approximation to the same value. Compare the four surface words to see how the same mathematical idea leads to different constructions.

The catalog contains **36 entries**, including constants and input variables. Try `log(2,8)` to ask which power of 2 gives 8. Try `sin(avg(sqr(1/2),sqrt(1/4)))` to follow a nested calculation from the inside out. The [operator reference](docs/user-guide.md#enter-an-operator) lists the names and input rules.

**Watch the precision marker.** Exact rational arithmetic preserves the fraction. A result marked ≈ is approximate, even if displayed as a fraction with a decimal in parentheses. For example, the computed fraction for π represents a finite approximation. Lane formulas may also have different valid inputs or rounding behavior.

![Four lane formulas and their corresponding constructions](docs/lanes.png)

## What can you recover by going backwards?

| Starting point | What to try | What you learn |
|---|---|---|
| A value | Search `7/10` in **Inverse** | Which saved or study constructions give this value? |
| A cell | Search `cell:4,1,5,2` | Which indexed paths end at these counts? |
| A cell and rank | Search `4,1,5,2#46204` | Which word has this position, and which records use it? |
| A point in the viewer | Choose **Inverse at point** in ordered or cell mode | Which records match this prefix's exact word or its counts? |
| An operator and a target | Choose **Recover input** in **Four lanes** | Can the app find an input on the selected branch, keeping the other input fixed? |

An address recovers one **word**. Several records can use it. A result can also have many possible inputs. Squaring either 2 or −2 gives 4, for example. Use the stored inputs, lane and occurrence to identify the particular calculation.

**Solve** proposes candidates from a bounded search. The modified JEPA model (Joint Embedding Predictive Architecture) ranks them by learned similarity. C′ evaluates the candidates and the inverse checks test their encodings. The model's score measures similarity, not proof. Previewing a proposal leaves it unsaved until you choose **Save & load**.

## How the knowledge graph grows

The **Ontology** tab answers questions about relationships. A **node** is an item, such as a term, operator or output. An **edge** is a directed relationship, such as “uses this as its left input.” In `1 + 1`, you can follow the two input positions separately even though both contain 1.

Calculate an expression, open **Ontology**, select a term and choose **Map links**. **Mapped** draws links between the selected records and their positions in the tetrahedron. Choose **View in Pascal 3D** to examine a path. If several records land on one point, cycle through them to inspect each occurrence.

![Mapped view linking groups of records to their positions in the tetrahedron](docs/mapped.png)

Successful calculations are saved locally in your Qt application data directory, normally `~/.local/share/SHADOWS/shadows-v3/`. Identical replays reuse existing records. The graph also has its own encoding for ordered connections. A graph address describes those connections, while a surface address describes syntax and an execution address describes recorded steps.

### What comes with a fresh clone?

The calculator, four lanes, local graph, inverse search, 36 study examples and 597 imported proof bindings work without a model download or a separate app checkout. A proof binding links records. Its presence alone does not establish the mathematical statement.

The optional research snapshot adds the **Whole graph** archive and indexed readings. The snapshot files are absent from this repository. The [historical audit](docs/construction-map.md) records 4,226,230 graph nodes, including sources and references, and 2,897,968 mathematical readings. Of those readings, 2,749,951 have exact signed histories. The rest retain interval, guard or open-input evidence. These counts describe different collections and should not be added together.

If you have the matching files, see [snapshot configuration and limits](docs/user-guide.md#data-and-limits). For local batch generation, see [generating constructions](docs/user-guide.md#generate-constructions-without-using-the-calculator). That guide also explains the difference between the number of calls, the number of primitive events and the factorial refinement setting.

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

## Optional Omarchy bar launcher

The [shell plugin](manifest.json) adds a △ button to the bar. Clicking it runs `shadows-v3`. The [preview](preview.png) shows the desktop app it opens. Install the app first with `bin/install` as described above, then check that `command -v shadows-v3` finds the executable in your session.

```sh
omarchy plugin add https://github.com/NB11B/shadows-v3.git --enable
```

The launcher is an [MIT-licensed](LICENSE) Omarchy bar widget. It requires Omarchy's Quickshell bar and the separately installed `shadows-v3` executable on the shell's PATH. Its only action is to ask the bar to run that fixed command on a left click. It does not install dependencies, access the network or read your calculation history.

### Remove the launcher

Run `omarchy plugin disable nb11b.shadows-v3` to hide the button temporarily. To remove the plugin checkout, run the following command.

```sh
omarchy plugin remove nb11b.shadows-v3
```

The desktop application and your saved calculations remain in place.

## Included in this repository

| Component | Source |
|---|---|
| C′ compiler, embedded runtime and DTBR library | [vendor/cprime](vendor/cprime) |
| C′ analytic core | [shadows_analytic_core.cprime](data/shadows_analytic_core.cprime) |
| CUDA inverse and long-inverse verification, wire sweep and incidence atlas | [vendor](vendor) |
| Modified constructive JEPA and candidate ranking | [model](backend/shadows_jepa) and [predictor](backend/predictor.py) |
| Calculator, operator lanes, inverse, ontology and tetrahedron | [backend](backend) and [Qt Quick](src) |
| Operator map, study examples and tests | [data](data) and [tests](tests) |

## Build, verify and explore further

- **C′** is the bundled language and compiler used to evaluate generated mathematical programs. The app needs a native linker and executable temporary storage at runtime.
- **CUDA** accelerates tasks such as checking address inverses and enumerating possible words in a cell. Ordinary calculations and CPU address recovery work without it. **Sweep cell** requires a compatible NVIDIA GPU.
- **Modified JEPA** learns from the bundled representations locally and ranks proposed constructions. See [engineering notes](docs/engineering.md) for its training inputs and limits.

Run `bin/test` to build the app, run unit tests and exercise the Qt interface with a temporary profile. Archive-dependent tests skip when the snapshot is absent. Use `SHADOWS_TEST_GPU=1 bin/test` for the GPU walkthrough with a compatible build.

[Full walkthrough and shortcuts](docs/user-guide.md) · [Inverse coverage](docs/inverse-coverage.md) · [Component audit](docs/component-audit.md) · [MIT license](LICENSE) · [Omacut attribution](docs/Omacut-LICENSE.txt)
