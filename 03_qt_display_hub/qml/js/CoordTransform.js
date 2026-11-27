.pragma library
function worldToPixel(xM, yM, originXM, originYM, resM, heightPx) {
    return {
        col: Math.floor((xM - originXM) / resM),
        row: heightPx - 1 - Math.floor((yM - originYM) / resM)
    };
}