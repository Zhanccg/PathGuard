.pragma library
// 高效定长环形数组，供 WaveformChart.qml 60FPS 绘制传感器实时曲线
function createRingBuffer(capacity) {
    return { capacity: capacity, data: [], push: function(v) {
        if (this.data.length >= this.capacity) this.data.shift();
        this.data.push(v);
    }};
}