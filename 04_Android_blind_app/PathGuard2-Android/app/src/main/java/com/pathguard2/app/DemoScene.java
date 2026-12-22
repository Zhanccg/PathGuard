package com.pathguard2.app;

/**
 * 内置教室演示场景（25m×25m 占位假地图），不连电脑时也能展示地图和 3 个目的地。
 */
public final class DemoScene {
    private DemoScene() {}

    private static final String MAP_PNG_BASE64 =
        "iVBORw0KGgoAAAANSUhEUgAAAPoAAAD6CAIAAAAHjs1qAAAEt0lEQVR42u3bPUpDQRSG4TQ2/oCFSKosIIVYSmoLCwsXILgDl+RO"
        + "XJZg6YGBSxAi15uZO3cmD3yFP2he7vfmOHKY1dn5jciJZOURCN1F6C5CdxG6i7Sg+9Xzu0jTobvQ/U/dHz6/5VDKVeXZHl/Kv3WP"
        + "H77dPlbJZvda66XHU5XrrL9nNVsG4yfqfrneHkq578bDqvK646mu757i+Wx2b0PW9y/7n07+evza+OU9PavZXjeVQvfiuudyPb5O"
        + "d7ovWveMrpvudF+07nldpzvdl6t7dtfpTvc2/lXNdY6nO92b0f34eU93urehe5azDd3pvlDdC4Xu1XS3VUVlq3rq0x2Vw4wKUdFd"
        + "hajorkJUdFchKroTCxXdUaGiOyq60x0V3W1VUdmqmu6oHGZUiIruKkRFdxWiorsKUdFdhajoTixUdEeFiu6o6G6rispW1XRHZbrT"
        + "HRXdVYiK7ipERXcVoqK7ClHRXYWo6K5CVHRHhaqA7gEt0lBMd1SmO91R0Z3uqOiuQlR0VyEquqsQFd1ViIruKkRFdxWiclfVrVBU"
        + "7qqiQuUwg4rudEdFd7qjorsKUdFdhajorkJUdFchKrqrEJWtqk0hKltVcxSVwwwqVHRHRXe6o6I73VHRne6o6K5CVHRXISq6qxCV"
        + "rapNISpbVRMLlcMMsVDRHRUquqOiO91R0Z3uqOhOd1R0VyEquqsQla2qTSEqW1UTC5XDjApR0Z1YqOiOChXdUdGd7qjoTndUdKc7"
        + "KrqrEFXvuge0SEMx3VGZ7nRHRXe6o6K7ClHRXYWo6K5CVHRXISq6qxAV3VWIyl1Vt0JRuauKCpXDDCq60x0V3emOiu4qREV3FaKi"
        + "uwpR0V2FqOiuQlS2qjaFqGxVzVFUDjOoUNEdFd3pjorudEdFd7qjorsKUdFdhajorkJUtqo2hahsVU0sVA4zxEJFd1So6I6K7nRH"
        + "RXe6o6I73VHRXYWo6K5CVLaqNoWobFVNLFQOMypERXdioaI7KlR0R0V3uqOiO91R0Z3uqOiuQlS96x7QIg3FdEdlutMdFd3pjoru"
        + "KkRFdxWiorsKUdFdhajorkJUdFchKndV3QpF5a4qKlQOM6joTndUdKc7KrqrEBXdVYiK7ipERXcVoqK7ClHZqtoUorJVNUdROcyg"
        + "QkV3VHSnOyq60x0V3emOiu4qREV3FaKiuwpR2araFKKyVTWxUDnMEAsV3VGhojsqutMdFd3pjorudEdFdxWiorsKUdmq2hSislU1"
        + "sVA5zKgQFd2JhYruqFDRHRXd6Y6K7nRHRXe6o6K7ClH1rntAizQU0x2V6U53VHSnOyq6qxAV3VWIiu4qREV3FaKiuwpR0V2FqNxV"
        + "dSsUlbuqqFA5zKCiO91R0Z3uqOiuQlR0VyEquqsQFd1ViIruKkRlq2pTiMpW1RxF5TCDChXdUdGd7qjoTndUdKc7KrqrEBXdVYiK"
        + "7ipEZatqU4jKVtXEQuUwQyxUdEeFiu6o6E53VHSnOyq60x0V3VWIiu4qRGWralOIqp2tajJ+QuJNNuY9mt6LIhkzqDtF9wlJun99"
        + "XCTd44NIUvzXx/t/ekTyZlbdx093xUhl3UW6DN2F7iJ0F6G7CN1F6C5SKz9bRfjyuy/UhQAAAABJRU5ErkJggg==";

    public static Protocol.SceneMeta create() {
        Protocol.SceneMeta f = new Protocol.SceneMeta();
        f.sceneId = "classroom_fake_v2";
        f.sceneName = "教室演示场地占位地图";
        f.hasMap = true;
        f.hasPois = true;
        f.mapInfo.widthPx = 250;
        f.mapInfo.heightPx = 250;
        f.mapInfo.resolutionM = 0.1;
        f.mapInfo.originXM = 0.0;
        f.mapInfo.originYM = 0.0;
        f.mapPngBase64 = MAP_PNG_BASE64;
        String[][] pois = {
            {"poi_front_seat", "前排座位区", "11.5", "20.0"},
            {"poi_door", "教室门口", "3.3", "1.8"},
            {"poi_back_window", "后排靠窗座位", "22.0", "22.0"}
        };
        for (String[] p : pois) {
            Protocol.Poi poi = new Protocol.Poi();
            poi.id = p[0];
            poi.name = p[1];
            poi.xM = Double.parseDouble(p[2]);
            poi.yM = Double.parseDouble(p[3]);
            f.pois.add(poi);
        }
        return f;
    }
}
