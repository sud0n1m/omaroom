// Pure fitted 16:9 gallery. Ties keep fewer columns; no minimum can overflow.
function fitGrid(count, width, height, gap, aspect) {
    var best = { columns: 0, rows: 0, width: 0, height: 0 }
    if (count <= 0 || width <= 0 || height <= 0 || aspect <= 0) return best
    for (var columns = 1; columns <= count; ++columns) {
        var rows = Math.ceil(count / columns)
        var w = Math.max(0, Math.min((width - (columns - 1) * gap) / columns,
                                   (height - (rows - 1) * gap) / rows * aspect))
        if (w > best.width)
            best = { columns: columns, rows: rows, width: w, height: w / aspect }
    }
    return best
}
// Keep model/delegate identity in QML; this list supplies fitted indices only.
function galleryPeople(people, smallSelf) {
    var others = people.filter(function(p) { return !p.self })
    return smallSelf && others.length > 0 ? others : people
}

// Zoom-style paging: at most perPage tiles are laid out (and so subscribed);
// the rest are reached with PageUp/PageDown. page is clamped to the range.
function pageCount(count, perPage) {
    return perPage > 0 ? Math.max(1, Math.ceil(count / perPage)) : 1
}
function galleryPage(people, page, perPage) {
    if (!(perPage > 0) || people.length <= perPage) return people
    var p = Math.max(0, Math.min(page, pageCount(people.length, perPage) - 1))
    return people.slice(p * perPage, (p + 1) * perPage)
}

function placedGrid(count, width, height, gap, aspect) {
    var fit = fitGrid(count, width, height, gap, aspect)
    fit.tiles = []
    if (!fit.columns) return fit
    for (var i = 0; i < count; ++i) {
        var row = Math.floor(i / fit.columns)
        var rowCount = Math.min(fit.columns, count - row * fit.columns)
        fit.tiles.push({x: (width - rowCount * fit.width - (rowCount - 1) * gap) / 2 +
                         (i % fit.columns) * (fit.width + gap),
                        y: (height - fit.rows * fit.height - (fit.rows - 1) * gap) / 2 +
                         row * (fit.height + gap), width: fit.width, height: fit.height})
    }
    return fit
}
function overlaps(a, b) {
    return a.width > 0 && a.height > 0 && b.width > 0 && b.height > 0 &&
        a.x < b.x + b.width && b.x < a.x + a.width &&
        a.y < b.y + b.height && b.y < a.y + a.height
}
// Bottom-right dock: first keep natural letterbox/short-row space. If occupied,
// maximize uniform tile size across two safe refits: above or left of the dock.
// This conservative rectangular refit keeps all rows centered and never covers
// a face. It does not promise an optimal irregular packing around the corner.
function fitExcluding(count, width, height, gap, aspect, dock) {
    var natural = placedGrid(count, width, height, gap, aspect)
    natural.reserved = false
    var padded = dock ? {x: dock.x - gap, y: dock.y - gap,
                         width: dock.width + 2 * gap, height: dock.height + 2 * gap} : null
    if (!padded || !natural.tiles.some(function(t) { return overlaps(t, padded) })) return natural
    var above = placedGrid(count, width, Math.max(0, Math.min(height, dock.y - gap)), gap, aspect)
    var left = placedGrid(count, Math.max(0, Math.min(width, dock.x - gap)), height, gap, aspect)
    var fit = above.width >= left.width ? above : left
    fit.reserved = true
    return fit
}
// Only the Small-gallery N+1 candidate changes its final row alignment.
// Align that row to the widest centered row, retaining dimensions and order.
function placedSelfGrid(count, width, height, gap, aspect) {
    var fit = placedGrid(count + 1, width, height, gap, aspect)
    if (!fit.columns) return fit
    var first = Math.floor(count / fit.columns) * fit.columns
    var lastCount = count + 1 - first
    var shift = (fit.columns - lastCount) * (fit.width + gap) / 2
    for (var i = first; i < fit.tiles.length; ++i) fit.tiles[i].x += shift
    return fit
}
// Small-self gallery policy. The corner is independent of the chosen layout,
// avoiding a feedback loop when the dock moves into the final N+1 slot.
function fitSmallSelf(count, width, height, gap, aspect, corner, collapsed) {
    var natural = placedGrid(count, width, height, gap, aspect)
    if (count <= 1 || collapsed) {
        natural.dock = corner
        natural.kind = "overlay"
        return natural
    }
    var slots = placedSelfGrid(count, width, height, gap, aspect)
    var slot = slots.tiles.pop()
    if (!slot) { natural.dock = corner; natural.kind = "overlay"; return natural }
    var dw = Math.min(slot.width, 304, Math.max(0, width - 36))
    slots.dock = {x: slot.x + slot.width - dw, y: slot.y + slot.height - dw / aspect,
                  width: dw, height: dw / aspect}
    slots.slot = slot
    slots.kind = "slot"
    var previous = fitExcluding(count, width, height, gap, aspect, corner)
    previous.dock = corner
    previous.kind = previous.reserved ? "exclusion" : "free"
    // N+1 wins ties, including ordinary floating-point roundoff.
    return previous.width > slots.width + 0.000001 ? previous : slots
}
