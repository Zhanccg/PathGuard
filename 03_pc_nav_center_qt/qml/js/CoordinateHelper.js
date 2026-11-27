.pragma library
// 世界物理坐标 (m) 与 QML 画布像素坐标换算辅助函数 (严格遵守 contracts/00_team_division_and_coords.md)
function worldToCanvasPixel(xM, yM, originXM, originYM, resolutionM, mapHeightPx) {
    var col = Math.floor((xM - originXM) / resolutionM);
    var row = mapHeightPx - 1 - Math.floor((yM - originYM) / resolutionM);
    return { col: col, row: row };
}