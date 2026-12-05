// Widths are measured by the controls in each presentation, including padding.
// Modes: full, compact, essentials, essentials without hints, icons only.
// An item's optional `secondary` width (a joined segment such as the Mute
// caret) is added in every mode: it is as essential as its control.
function requiredWidths(items, more, gap) {
    return [0, 1, 2, 3, 4].map(function(mode) {
        const shown = mode < 2 ? items : items.filter(function(item) { return item.essential; }).concat([more]);
        return shown.reduce(function(sum, item) { return sum + item.widths[mode] + (item.secondary || 0); }, 0)
            + Math.max(0, shown.length - 1) * gap;
    });
}
function select(available, widths) {
    for (let mode = 0; mode < widths.length; ++mode)
        if (widths[mode] <= available) return mode;
    return widths.length - 1;
}
