# RichText

`authoring::RichText` shows a read-only paragraph whose text mixes styles, links and inline elements, such as `Press **Enter** to apply, or read the [editing guide].`, and wraps it as one flow. Use it where a plain [Text](../architecture/ui-model.md) would need several nodes in a Row that cannot wrap together: help lines with key names in bold, a sentence with a link that runs a command, or a status with a small badge in it. The [Inspector](inspector-hierarchy.md#help-topics) writes its help topics with it.

## Compose a paragraph

```cpp
namespace ui = kumihimo::authoring;
auto hint = ui::RichText({ui::RichSpan{"Press "}, ui::Strong("Enter"), ui::RichSpan{" to apply, or read the "},
                          ui::RichLink{"guide", "editing guide", "help.editing"}, ui::RichSpan{"."}},
                         {.node = {.id = "hint", .classes = {"muted"}}, .link = {.classes = {"help-link"}}});
```

The content is a list of `RichContent` pieces, in reading order:

- `RichSpan`: text with its own `style` and `classes`, which apply to every Text the span becomes. Use it for bold, color or size changes; `Strong(text)` is a span with weight 700. LF in a span's text starts a new line.
- `RichLink`: a command inside the text. `key` is unique and nonempty within the paragraph and forms the link's ID, `text` is nonempty and has no LF, and `action` is the command the link requests, such as showing a section or opening a page. `disabled` keeps the link visible without its action.
- Any `Element`, such as a Text badge, an icon Box or a Button, which flows with the text as one unit.

`RichTextProps` holds:

- `node`: the paragraph's props, with its required stable ID. Text styles set here, such as size and color, are inherited by every span and link.
- `link`: the classes, styles and source of every link. A `color` here also colors the links' underlines.

Text the paragraph does not style inherits its style as any Text does. Links read the `accent` [widget token](../architecture/styling.md#implemented-widget-looks), `text_disabled` while disabled, with a 1-unit underline of the same color 2 units above the bottom of their line; give them hover, press and focus styles with `link` classes, as for any other control. A RichText has no reactive values: compose it again when its text changes.

The paragraph fails with `rich_text_id` without a stable nonempty ID, `rich_text_content` without any content, `rich_link_keys` for an empty or repeated link key, `rich_link_text` for empty link text or text with LF, `rich_link_action` for a link without an action, `rich_text_link_id` when `link` has an ID, and `rich_text_limit` past the document's node limit. Link actions are registered in the `ValidationContext` like any other. Reserve the generated IDs:

- `<id>`: the paragraph, a Column projected as a `paragraph`.
- `<id>-line-<n>`: the wrapping Row of the `n`th line, counted from 1; LF starts the next one.
- `<id>-link-<key>`: a link, a Row holding its Text and its underline.
- `<id>-link-<key>-underline`: the link's underline.

Other parts have no ID.

## Line breaking

Each line is a Row with `flex_wrap: wrap` that holds the paragraph's text as units: the runs between two places where a line may break. A unit never wraps inside, so a line breaks only between units, and a unit wider than the paragraph overflows on its own line. A unit is one Text, link or element, or an anonymous Row holding several when no break falls between them, such as a bold word and the space after it.

A line may break:

- after one or more spaces, after a hyphen between letters and after a `/`, never before a space;
- between two Japanese characters, between Japanese and other text, and on either side of an inline element.

A line never breaks around a no-break space or word joiner, before closing punctuation or Japanese small kana, after opening punctuation and any spaces that follow it, or inside a number or an emoji sequence. These are the allowed breaks of the [Unicode rules](../architecture/text.md#implemented-line-breaking), the same as when a single Text wraps with a real font, read over the whole line, so a change of span makes no difference. Inside a link it never breaks, so keep link text short.

Units are laid out with the ordinary [Flex wrapping](../architecture/layout.md#implemented-flex-wrapping) rules. Trailing spaces count toward a unit's width, so a line can break one word earlier than a single wrapped Text would. Lines grow with their tallest unit: a larger span or a padded badge makes its line taller.

On each line, text of every size stands on one [baseline](../architecture/layout.md#implemented-baseline-alignment), also in links and in inline elements such as a badge. An inline element that shows no text, such as an icon, is centered on its line instead. Give an element an `align_self` of its own to place it otherwise: `baseline` stands an icon on the text's baseline. An element whose first part is not text, such as a Button with an icon, lines up that part's bottom edge.

## Keyboard and pointer

Each enabled link is a Tab stop in reading order, and Enter, Space, gamepad Activate or a press on its text or underline runs its command. A disabled link takes no focus or presses. Spans and the paragraph take no focus and have no action of their own. Inline elements keep their own focus and actions.

## Semantics and document vocabulary

The paragraph projects the additive `paragraph` role, named by all of its text joined without separators, including the text of its links and inline elements, so the name reads like the sentence: `Press Enter to apply, or read the editing guide.` Its spans get no entries. Each link is a `link` entry under it, named by its text, focusable and with its `activate` action while enabled; inline elements keep their own entries, such as a `button`. An agent reads the paragraph by its name and runs a link by activating it.

In UI JSON v1 the paragraph is a Box with `collection_role` `paragraph`, which cannot have an activate binding (`collection_action`), and a link is a Box with `collection_role` `link`, which requires one (`link_action`) and holds only noninteractive Text and presentational Boxes (`link_child`). Both roles are serialized like every [semantic role](../architecture/semantics.md#implemented-prototype-projection). Older readers reject them.

## Limits

Text is read only: there is no selection, copying or caret, and the paragraph is not a text input. There are no italic, underline or strikethrough spans other than links, because text styles carry only font, size, line height and weight. A word is never divided in an emergency; a long link or word overflows instead of wrapping inside; and a paragraph has as many nodes as it has units, so keep it to a few sentences. Each LF line is its own Row, and lines have no spacing other than the paragraph's `gap`. The roles are exposed to Kumihimo's semantic tree, inspection and agents only, not to native accessibility.

## Check it

`kumihimo_rich_text_tests` checks the parts and units, bold, span and link styles, Latin and Japanese breaking, inline elements, the baseline of mixed sizes, hard lines, wrapping at a narrow width, the underline's place, an oversized word, diagnostics, the `paragraph` and `link` roles and the paragraph's name, Semantic JSON, an inspection target, semantic activation, a disabled link in a semantic diff, an inline button, UI JSON validation and encoding, and a CPU frame with hit testing. The Inspector's `help` smoke checks its help paragraphs, bold keys, Tab order through the link and a press that shows the Items table.
