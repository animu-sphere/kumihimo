# Kumihimo UI JSON v1

This page defines the implemented encoding contract, not a stable release format. Model and lifetime rules belong to [UI model](../../docs/architecture/ui-model.md); validation/configuration evidence belongs to [support](../../docs/reference/support-matrix.md).

## Envelope and nodes

```json
{
  "version": 1,
  "root": {
    "type": "Box",
    "id": "menu",
    "children": [
      {"type": "Text", "id": "title", "properties": {"text": "Menu / メニュー"}},
      {
        "type": "Box",
        "properties": {"focusable": true, "labelled_by": {"ref": "title"}},
        "events": {"activate": "start_game"}
      }
    ]
  },
  "extensions": {"path-finder:editor": {"selected": "menu"}}
}
```

The caller must supply `start_game` in `ValidationContext.actions` to accept this example. Bindings serialize names only; runtime [pointer dispatch](../../docs/architecture/input.md) returns host action requests after [layout](../../docs/architecture/layout.md). No callback is serialized.

| Field | Required | Type / rule |
| --- | --- | --- |
| Document `version` | Yes | Numeric integer 1; other versions fail without implicit migration |
| Document `root` | Yes | Exactly one node |
| Document/node `extensions` | No | Object of namespaced extension keys to JSON values; default empty |
| Node `type` | Yes | Case-sensitive `Box` or `Text` |
| Node `id` | No | Nonempty UTF-8 string without ASCII controls; unique across the document |
| Node `classes` | No | Ordered array of distinct nonempty UTF-8 identifiers; default empty |
| Node `properties` | No | Object following the model's property vocabulary; default empty |
| Node `events` | No | Object of `activate`/`cancel` and tree-branch `expand`/`collapse` to registered host-action identifiers; default empty |
| Node `children` | No | Ordered array of nodes; default empty; Text must be a leaf |

Identifiers reject U+0000–U+001F and U+007F; no other normalization is performed. Case and Unicode bytes are significant. A reference is an object containing exactly `ref`, whose value is an author ID. Forward references are allowed. Missing targets fail; this slice validates existence only, without relationship/focus behavior.

The properties below are additive v1 vocabulary: existing documents retain their encoding, and older readers reject each one as an unknown property.

The Text-only reference `properties.label_for` is additive v1 vocabulary, absent meaning no labelled control. It names the control a [Label](../../docs/architecture/ui-model.md#implemented-c-form-authoring) describes. Only its existence is validated; [input](../../docs/architecture/input.md#implemented-label-press-focus) resolves it for a host press policy that focuses the target. It changes no semantics, focus order or host state.

The optional Box-only boolean `properties.separator` defaults to false without being materialized. When true it projects a separator role through [semantics](../../docs/architecture/semantics.md); its registered `activate` action, when eligible, requests host adjustment. This additive vocabulary introduces no widget node kind or callback. Older builds that do not recognize the marker reject it as an unknown property; migrate explicitly when exchanging documents with those builds.

The Box-only string `properties.toggle_role` is additive v1 vocabulary: `checkbox` or `switch`, absent meaning none. A toggle requires a boolean `selected` (its checked state) and an activate action, and cannot combine with a collection role, `modal`, `separator` or `scrollbar`. It projects the [controlled Checkbox/Switch](../../docs/guides/checkbox-switch.md) roles; it does not mutate host state.

The Box-only strings `properties.edit_role` and `properties.edit_value` are additive v1 vocabulary. `edit_role` is `text_input`, `number_input`, `text_editor`, `search_input` or `combobox`; `edit_value` is the input's presented text, a combobox's selected label, a color picker's `#RRGGBB` color or a table cell's value. Each requires the other and an activate action, except that the `combobox`, `color_picker`, `cell` and `grid_cell` collection roles carry `edit_value` without `edit_role`, and a Box with an activate action and no other role, such as a Slider, can, and an edit role cannot combine with `toggle_role`, a collection role, `modal`, `separator` or `scrollbar`. The `combobox` edit role is an editable query field: it also requires `expanded` (`combobox_state`) and is the only edit role that may carry `expanded` and `expand`/`collapse` bindings. They project the [TextInput/NumberInput](../../docs/guides/text-number-input.md), [TextEditor](../../docs/guides/text-editor.md), [SearchBox](../../docs/guides/search-box.md) and [SearchableComboBox](../../docs/guides/searchable-combobox.md) roles and `value`; they do not encode editing state or mutate host state.

The Box-only strings `properties.external_texture` and `properties.external_texture_fit` are additive v1 vocabulary. `external_texture` names a host texture slot: a nonempty identifier without ASCII controls. `external_texture_fit` is `fill`, `contain` or `cover` (absent: `fill`, never materialized) and is inert without a slot. A slot cannot combine with a collection role, `toggle_role`, `edit_role`, `modal`, `separator` or `scrollbar`. The slot projects the `image` role; the image itself is bound by the host for each frame and is never encoded. See [external textures](../../docs/architecture/rendering.md#implemented-external-textures).

The Box-only string `properties.vector_image` is additive v1 vocabulary: SVG markup in the [icon subset](../../docs/guides/vector-image.md#supported-svg), absent by default. Validation parses it and reports `invalid_svg`, `unsupported_svg` or `svg_limit` at the property, with the SVG byte offset in the message. Paint draws it in the Box's content box; it changes no layout or input. With a `labelled_by` reference and no other role, the Box projects the `image` role.

The Box-only boolean `properties.progress_bar` and number `properties.progress_value` are additive v1 vocabulary. `progress_bar` (absent: false, never materialized) marks a progress indicator; `progress_value` is its completed fraction, finite in [0, 1], and requires the marker. Without a value the indicator is indeterminate. The marker cannot combine with bindings, `focusable`, a collection, toggle or edit role, `edit_value`, an external texture, `modal`, `separator` or `scrollbar`. They project the [ProgressBar](../../docs/guides/progress-bar.md) role and its percentage `value`; they encode no work or clock.

The Box-only string `properties.live_region` is additive v1 vocabulary: `status` or `alert`, absent by default. It marks a notice that projects the `status` or `alert` [Toast](../../docs/guides/toast.md) role. It cannot combine with bindings, `focusable`, a collection, toggle or edit role, `edit_value`, an external texture, `modal`, `separator`, `scrollbar` or `progress_bar`; controls go inside it. It encodes no list, order or clock.

The Box-only boolean `properties.scrollbar` is likewise additive v1 vocabulary, absent meaning false without materialization. A true marker cannot combine with `separator`, `modal` or a collection role. It projects the [controlled scrollbar](../../docs/guides/scrollbar.md) role and ordinary eligible activate action; it does not encode or mutate host scroll state.

The additive popup vocabulary also remains version 1:

- Box-only `popup_anchor` is a nonempty UTF-8 author-ID **string**, not a strict reference. Missing targets are legal lifecycle state and suppress the popup's layout. A popup is a layer: it may be declared at any depth below the root. No layer or layer descendant may be an anchor, except that a submenu, a Box with `collection_role: menu`, may anchor to a `menu_item` carrying `expanded` directly inside a menu popup earlier in tree preorder.
- Box-only `popup_side` is exactly `bottom`, `top`, `left` or `right` (absent: `bottom`); `popup_gap` is a finite nonnegative number no greater than the maximum finite float (absent: 4). Box-only boolean `popup_match_width` (absent: false) makes a bottom/top popup at least as wide as its anchor. All three are inert without `popup_anchor`; `popup_match_width` is also inert for left/right sides and point placement.
- Box-only `popup_x` and `popup_y` are optional paired finite numbers within float range. Both require `popup_anchor`. They specify a root-logical point, overriding side/gap, with the same viewport shift and anchor-visibility rules.
- Box/Text `pointer_events` is boolean (absent: true). False excludes the entire subtree from pointer hits, but does not disable semantic text or keyboard focus.
- Box-only `drag_preview_x` and `drag_preview_y` are paired finite numbers within float range marking a [drag preview](../../docs/guides/drag-preview.md): a layer declared at any depth below the root, without `popup_anchor` or `modal`, placed beside that root-logical pointer. Its subtree is excluded from pointer hits whatever `pointer_events` says and from semantics, and cannot carry bindings, a true `focusable`, `label_for` or a collection, toggle or edit role. Box-only `drag_preview_offset` is a finite nonnegative number within float range (absent: 14) and requires the pair. Popups cannot anchor to a preview or its descendants.
- Box-only boolean `portal` (absent: false) marks a [Portal](../../docs/guides/portal.md): a layer declared at any depth below the root, placed against the root boundary like an absolute child. It cannot also carry `popup_anchor`, `modal` or the drag-preview pair (`portal_layer`), nor an `activate` binding of its own (`portal_action`). Popups cannot anchor to it or its descendants.
- Box-only boolean `floating` (absent: false) marks a [floating panel](../../docs/guides/floating-panel.md): it requires `portal: true` (`floating_layer`) and an ID (`floating_id`), and excludes the collection, toggle and edit roles, `external_texture`, `separator`, `scrollbar` and `progress_bar` (`floating_role`). It is a non-modal `dialog`. Box-only `floating_x` and `floating_y` are paired finite numbers within float range, on a `floating` Box alone (`floating_position`), that give its root-logical corner.
- No layer, whether `portal`, `popup_anchor`, `modal` or a drag preview, may be the root (`layer_root`).

These are ordinary typed properties; defaults are never materialized by serialization. Their placement and interaction meanings belong to [layout](../../docs/architecture/layout.md#implemented-portals) and [input](../../docs/architecture/input.md#implemented-popup-and-tooltip-interaction). Older builds reject the new properties; the envelope version is not a backward-reader compatibility claim.

Unknown fields fail at every schema level. Unknown properties and bindings fail rather than being silently preserved. Extension keys must have a nonempty namespace and suffix separated by `:`. Extension values may contain nested objects/arrays, strings, finite numbers, booleans, or null. Metadata has no runtime behavior. It is semantically preserved; whitespace, object member order, numeric spelling, and escape spelling are normalized.

Box-only boolean `modal` is another additive v1 property (absent: false). At most one true marker is allowed; it requires a stable ID and is a layer declared at any depth below the root, presented above the other layers. It cannot also carry `popup_anchor` or a layer-level `activate` binding. Popups cannot anchor to it or its descendants. Closure uses ordinary `display: none` styles, not a serialized host callback/open-state mechanism. [Layout](../../docs/architecture/layout.md#implemented-modal-placement), [input](../../docs/architecture/input.md#implemented-modal-interaction) and [semantics](../../docs/architecture/semantics.md#implemented-prototype-projection) own its bounded placement, eligibility and `dialog` role. Older readers reject the unknown marker; ordinary Box/Text identity and canonical encoding remain unchanged.

## Canonical output

The additive collection vocabulary remains version 1. Box-only `collection_role` is `list`, `tree`, `menu`, `radio_group`, `tab_list`, `listbox`, `toolbar`, `combobox`, `group`, `color_picker`, `menu_bar`, `status_bar`, `breadcrumb`, `list_item`, `tree_item`, `menu_item`, `menu_item_checkbox`, `menu_item_radio`, `radio`, `tab`, `option` or one of the table roles below. Items are direct children of their matching collection. Optional boolean `selected` belongs only to list/tree items, radios, tabs, options and the menu items `menu_item_checkbox` and `menu_item_radio`, which require it and of which any number may be selected, with at most one selected item per other collection unless that collection is a list or tree whose optional boolean `multiselectable` is true; `multiselectable` belongs only to a list or tree; optional boolean `expanded` belongs only to tree items (absence denotes a leaf), menu items that open a submenu, comboboxes and color pickers (required). Optional `tree_parent` is a strict reference to an earlier logical ancestor item in the same flat tree. Logical subtrees must be contiguous in preorder and at most 64 levels deep. Optional number `item_count` belongs only to a list or tree and is a whole number within 2^53 - 1; optional number `item_position` belongs only to a direct list/tree item of a collection with `item_count`, is a whole number from 1 to that count and strictly increases in collection order. They describe a [virtual collection's](../../docs/guides/virtual-list.md) logical rows. Expansion bindings require a tree item with expanded state. A menu requires a stable ID and `popup_anchor`; every menu item, radio and tab requires an activate action, while collections, toolbars, groups, status bars and breadcrumbs themselves take none. A `status_bar` holds ordinary content, such as the Text items of a [StatusBar](../../docs/guides/status-bar.md), and a `breadcrumb` holds ordinary content, such as the step buttons, separators and current Text of a [Breadcrumb](../../docs/guides/breadcrumb.md); older readers reject these values. A group names related ordinary controls, such as [VectorInput](../../docs/guides/vector-input.md) components. Menus contain items and noninteractive Text labels; item children are noninteractive Text, not nested controls. Tab lists likewise contain tabs and noninteractive Text, and tabs contain only noninteractive Text. No collection role, including another toolbar, may appear inside a toolbar; a combobox or color picker may. A menu bar's direct children are noninteractive Text or menu triggers, Boxes without a collection role that carry an activate action and `expanded`; it takes no action and holds no collection role ([MenuBar authoring](../../docs/guides/menu-bar.md)). A combobox requires an activate action, `expanded` and `edit_value`, and contains only noninteractive Text. A listbox requires a stable ID and `popup_anchor` and contains options and noninteractive Text; every option requires an activate action and contains only noninteractive Text. A color picker requires an activate action, `expanded` and `edit_value`, and contains only noninteractive Text or Boxes without a collection role; its popup panel is an ordinary anchored group. [Collection authoring](../../docs/guides/tree-list.md), [menu authoring](../../docs/guides/menu-context.md), [RadioGroup authoring](../../docs/guides/radio-group.md), [Tabs/Toolbar authoring](../../docs/guides/tabs-toolbar.md), [ComboBox authoring](../../docs/guides/combobox.md) and [ColorPicker authoring](../../docs/guides/color-picker.md) own controlled application state; properties do not mutate host state or automatically change document styles. Older readers reject this new vocabulary. Existing documents keep their canonical encoding.

Tables add the `table`, `data_grid`, `table_row`, `column_header`, `cell` and `grid_cell` values to `collection_role`. Place rows directly under `table` or `data_grid`. A row contains column headers or the corresponding body cells, `cell` for `table` and `grid_cell` for `data_grid`. The body cells require the Box-only string `edit_value` and can use `labelled_by` to refer to their column header. A grid cell can take focus and request an action or contain ordinary controls. Tables, row owners, headers and read-only cells carry no focus or bindings. A column header can hold a Box with `separator`, which can take focus and an activate action, such as the handle that resizes the column; older readers reject it there. The [Table and DataGrid guide](../../docs/guides/table.md) covers the generated layout and IDs.

A `tree_table` collection is a tree whose items are table rows. Its direct children are noninteractive Text, one `table_row` of `column_header` entries and `tree_item` rows. Those rows follow the tree rules above, including `tree_parent`, `expanded`, `selected` and the expansion bindings, and contain only `grid_cell` entries; a `tree_item` of a plain `tree` contains none. Optional `multiselectable` also belongs to a tree table. The owner, its header row and headers carry no focus or bindings. Older readers reject the value. The [TreeTable guide](../../docs/guides/tree-table.md) covers the generated layout and IDs.

A RichText paragraph adds the `paragraph` and `link` values to `collection_role`. A `paragraph` holds ordinary content, such as the wrapping line Rows of a [RichText](../../docs/guides/rich-text.md), and cannot have an activate binding (`collection_action`). A `link` requires an activate action (`link_action`), takes focus like any other activate Box, and its direct children are noninteractive Text or Boxes without bindings, focus or a collection role (`link_child`). A link need not be inside a paragraph. Older readers reject these values.

- UTF-8 without BOM, compact JSON, exactly one trailing LF.
- Every object uses ascending string byte order, including properties and metadata.
- Child/class/metadata array order is preserved.
- Absent optional empty containers are omitted; `id` remains absent when unauthored.
- Quotation marks/backslashes are escaped; controls use lowercase `\u00xx`; other UTF-8 is emitted directly. Unicode escape input and valid surrogate pairs decode to UTF-8.
- All numbers use finite binary64 values. `std::to_chars` general formatting emits the shortest round-tripping representation; negative zero saves as `0`. Large integers in metadata follow binary64 precision and are not arbitrary-precision integers.

Repeated save/load/save is byte-stable on the validated toolchain. Child order is semantic; changing it does not create an equivalent document. Platform-independent runtime semantics are intended, while other toolchains remain unvalidated.

## Rejection and bounds

`load_document` and `save_document` return a value only on success. JSON parsing/schema conversion stops at its first error; semantic validation collects independent errors in deterministic traversal order. Duplicate JSON members, malformed escapes, invalid UTF-8, non-finite/unrepresentable numbers, trailing data, comments, and trailing commas fail.

Limits: 4 MiB of input/output UTF-8, 64 node levels (root = 1), 10,000 nodes, and 256 JSON value nesting levels (envelope = 0). The same node and metadata depth checks apply to builder-created documents. The output byte limit includes LF. Input and canonical output sizes can differ; a source within the input limit can exceed the output limit after normalization and fail saving. There is no unlimited-input guarantee. Callers remain responsible for memory used to construct their own values.

Diagnostics carry a stable code, error severity, an escaped JSON-pointer path, an actionable message, and a zero-based UTF-8 byte offset for loaded input. Schema/semantic diagnostics point to the offending value when present, otherwise the closest containing value. Syntax offsets identify the parser position; invalid raw UTF-8 is reported at the document boundary. Builder diagnostics have no source offset. [`text_position`](../../docs/architecture/ui-model.md#implemented-document-reload-helpers) converts an offset into a 1-based line and column for display; diagnostics themselves carry no line/column spans, and warning policies remain future work.

The canonical [fixture](../../tests/serialization/fixtures/menu.json) and [checks](../../tests/serialization/document_tests.cpp) exercise normalization, metadata, Unicode, numeric precision, limits, references, and failures. Core APIs consume/produce strings; filesystem/network loading is host-owned.
