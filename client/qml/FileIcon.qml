import QtQuick
import QtQuick.Window

// Document icon colored by file type (zip, rar, pdf, docx, mp4...) — drawn on the C++ side
Image {
    id: fi
    property string fileName
    readonly property string ext: fileName.lastIndexOf(".") > 0 ? fileName.substring(fileName.lastIndexOf(".") + 1).toLowerCase() : ""
    width: 40
    height: 48
    source: "image://fileicon/" + (ext !== "" ? ext : "_")
    sourceSize.width: Math.ceil(width * Screen.devicePixelRatio)
    sourceSize.height: Math.ceil(height * Screen.devicePixelRatio)
    smooth: true
    cache: true
}
