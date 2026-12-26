# Image Math

**Tools ▸ Image Math** (Ctrl+Shift+M) opens a panel that computes an
expression over images, such as `flat1 - flat2` or
`raw - median(raw, axis=1)`, into a new target. The inputs are
[targets](opening-data.md#several-files-at-once-targets): opened files,
images from Python and earlier results, by the names the Targets panel
shows. Nothing is changed in place: the result is always a new target.

## Writing an expression

The syntax is numpy's, with a few differences listed below.

- **Inputs:** a target's name (`flat1`), any name in backquotes
  (`` `flat_001[AMPE]` ``), or a label such as `A` bound to an image in
  the inputs table.
- **One layer of a mosaic:** `flat1['AMPE']` picks a layer by its name,
  or by its [profile](profiles.md) label (`flat1['5E']`). It acts as a
  one-layer image: `flat1['AMPF'] - flat1['AMPE']` gives one layer, and
  `exp - exp['AMPE']` subtracts that amplifier from every layer. Typing
  `[` after a name adds the quotes and lists its layers; a name that
  matches no layer is an error listing them. Header values work on it
  too: `flat1['AMPE'].GAIN`.
- **Header values:** `flat1.EXPTIME` reads a keyword from the layer's
  header, falling back to its file's primary header, so
  `flat1 / flat1.EXPTIME` gives counts per second.
- **Operators:** `+ - * / // % **` (`^` also means power); comparisons
  `== != < <= > >=` give 1 or 0; `&`, `|` and `~` (or `and`, `or`,
  `not`) are logical. Unlike numpy, `&` and `|` bind more loosely than
  comparisons, so `A > 1 & B < 2` needs no brackets.
- **Bitwise:** `raw << 2` and `raw >> 2` shift by that many bits, with
  Python's precedence (after `+` and `-`, before comparisons). The others
  are functions, as `&`, `|` and `~` are logical: `bitwise_and(x, y)`,
  `bitwise_or`, `bitwise_xor` and `bitwise_not(x)`. So `bitwise_and(dq, 4)`
  is 4 where that flag is set. They work on whole numbers, also in
  floating-point images; a pixel that is not one gives NaN, as does a
  negative shift (round first: `trunc(x) >> 2`). Unlike numpy, `<<` does not
  drop bits at the width of the pixel type, and `bitwise_not` is always
  signed (`bitwise_not(0)` is -1). A float32 result holds whole numbers
  exactly up to 24 bits; choose float64 for longer ones, such as two 16-bit
  words joined by `bitwise_or(high << 16, low)`.
- **Functions:** `sqrt`, `log`, `exp`, `abs`, `where(cond, a, b)`,
  `clip(x, lo, hi)`, `minimum`, `maximum`, `isnan` and more; F1 lists
  them all with what they do.
- **Reductions:** `mean`, `median`, `sum`, `min`, `max`, `std`, `var`,
  `percentile` and their `nan` forms. Without `axis` they give one value
  for the image; `axis=1` (or `'x'`) gives one per row, `axis=0` (or
  `'y'`) one per column, and `axis='plane'` one per pixel across a cube.
  The reduced axis is kept with size 1, so `raw - mean(raw, axis=1)`
  subtracts each row's own mean.
- **Constants:** `nan`, `inf`, `pi`.

Images of different shapes combine the numpy way: a row or column
profile, or a single value, applies across the whole image.

**Mosaics** are computed layer by layer. Layers are matched by name,
then by their [profile](profiles.md) label, then by position. A layer
missing from one input is left out, and the panel says which. A
single-layer input applies to every layer.

## The editor

- Names, brackets and quotes are coloured as you type. An input that
  matches an image is shown differently from a label bound in the table
  and from a name that matches nothing.
- Typing `(`, a backquote or a quote adds the closing one; typing the
  closer steps over it, and Backspace in an empty pair removes both. The
  bracket matching the one at the cursor is highlighted, and an
  unmatched one is shown as an error.
- A list of matching names and functions drops down as you type (Ctrl+Space
  opens it anywhere); Tab or Enter takes the highlighted entry, Escape
  closes the list. After a backquote it lists every image; after
  `flat1.` it lists that image's header keywords with their values.
  Inside a function's brackets, a tooltip shows what it takes.
- **Enter** runs the expression, **Shift+Enter** starts a new line,
  **Up** and **Down** step through earlier expressions, **F1** opens the
  function reference.

The expression is checked as you type. Below it the panel shows the
result it would make ("→ math (flat1): 2 layers, 2048 × 4096, float32")
and any notes, or the error, underlined in the expression.

## Inputs, result and recipes

The **inputs table** lists the expression's inputs. Choose an image for
a label such as `A` there; an image's own name is bound to that image
unless you choose another. So `(A - B) / 2` works for any pair of
images, and can be saved as a recipe.

The **Result** field names the new target. Left empty, the result is
called `math (first input)`, or `math (flat1) (2)` and so on if that
name is taken, so an earlier result is not replaced. A name you type
replaces a target of that name, but never one of the expression's
inputs. The result keeps the first mosaic input's placement, trims,
turns, world coordinates and ROIs, so ROI statistics on
`flat1 - flat2` work straight away; its levels and colour map start
fresh. The pixel type is float32 unless you choose float64; the
arithmetic is done in double precision either way.

The **Recipes** button holds saved expressions: *Save as Recipe…*
keeps the expression with a name, a description and what each label is
for (from the inputs table), and choosing a recipe puts it back. It also
lists the history of expressions run, and the function reference.
Recipes and history are remembered between runs.

From Python, `v.math("flat1 - flat2")` does the same (see the
[Python guide](../python/guide.md)).

## Results that follow their inputs

Tick **Recompute when inputs change** before running, and the result is
computed again whenever one of its inputs changes: shown anew, reloaded
(Ctrl+M, *Open Whole Exposure*), updated from Python or streamed, or
itself a result that was recomputed. So `raw - dark` follows a live
stream from Python, and a chain of results follows its first input. The
result keeps its own levels, colour map, ROIs and view when it is
recomputed. Its Targets panel entry shows ⟳.

- If an input no longer fits (a different size, say), the old result
  stays, greyed in the Targets panel, with the reason in its tooltip; it
  is recomputed again once the inputs fit.
- Renaming an input carries over to the expression
  (`raw - dark` becomes ``raw - `dark frame` ``) or to its label's
  binding.
- Closing an input stops the result following, keeping what it has.
- A result that would recompute in a loop (its input computed from it)
  is refused.

Right-click a result in the Targets panel for **Recompute When Inputs
Change** (on or off), **Recompute Now**, and **Edit in Image Math**,
which puts its expression, bindings and name back in the panel to
change and run again. Its tooltip shows the expression and bindings.

Running from the panel and recomputing happen on a worker thread, so the
window stays responsive ("Computing…" shows meanwhile). When a stream
updates an input faster than the result can be computed, only the latest
frame is computed.

## Not yet

- `v.math()` from Python computes on the window's thread, as other
  requests do.
