# Geeqie Plus

A modified version of [Geeqie](https://github.com/BestImageViewer/geeqie), the
free image viewer and organizer, with livelier slideshows, a random sort order
and a portable Windows version. This is an unofficial fork and is not supported
by the Geeqie project.

## Download

| | |
| --- | --- |
| **Windows, portable** | [Download the ZIP](https://github.com/trugdoor-spec/geeqie_plus/releases/download/continuous/geeqie-windows-x86_64-portable.zip), extract all of it, then start `Geeqie.exe` |
| **Windows, installer** | [Download the setup program](https://github.com/trugdoor-spec/geeqie_plus/releases/download/continuous/geeqie-windows-x86_64-setup.exe) |
| **Linux** | [Download the AppImage](https://github.com/trugdoor-spec/geeqie_plus/releases/download/continuous/Geeqie-latest-x86_64.AppImage) |

These are pre-release builds, made automatically from this repository. The
Windows files are not signed, so Windows may show an "unknown publisher"
warning.

## What is different from Geeqie

### Slideshow effects

* Photos can slowly zoom, pan, glide, tilt or tilt in 3D while they are shown. Each photo gets a random mix of the effects you choose, or all of them.
* Small and large photos are shown at the same adjustable size, 85 % of the screen by default, which leaves room for tilted corners. Zooming out ends with all four corners in view; zooming in starts from there.
* A control panel adjusts the effects, display time and transitions while the slideshow runs, also in fullscreen. Changes appear on the current photo straight away.
* **Subtle** and **Lively** presets give you a quick start.
* Cross-fades are smoother, especially on 4K screens.

The effects are off by default. Start a slideshow, then press
**Ctrl+Shift+F** or choose **View → Slideshow → Slideshow effects…** to open
the panel. Nothing moves if animations are turned off in your system settings.

### Random sort order

Choose **Random** as the sort order to shuffle the file list itself, not just
the slideshow.

### Images from subfolders

Click the button next to the sort order, or choose **View > Files and Folders >
Include Subfolders**, to list the images from all subfolders too. Combined with
the random sort order, a slideshow shuffles a whole photo collection.

### Large folders and Windows snapping

Folders with thousands of photos open much faster. On Windows, the window has a
normal title bar, so it can be dragged to the edges of the screen to snap it.

### Several windows

Press **Ctrl+N** to open another window, each with its own folder and slideshow.
On Windows, opening Geeqie again does the same, for example with Shift+click on
its taskbar icon. All windows are restored at the next start.

To run fully separate copies instead, turn on **Preferences > Windows > Start a
separate copy each time Geeqie is opened**. They use the same settings and marks, and
the last one to close saves its own.

### Dragging photos into other Windows programs

Drag photos from the file list into web pages such as ComfyUI, or into other
programs. The original Windows version does not hand over the files.

### Portable Windows version

Settings, collections and thumbnails stay in a `settings` folder next to the
program, so you can carry it on a USB drive. It can run alongside an installed
Geeqie.

### Fixes

* Leaving fullscreen while a photo is still loading no longer crashes Geeqie.
* On Windows, folders and files can have names in any language. Geeqie crashed when a folder had a name such as "Müller".
* The fullscreen background keeps its color during a slideshow.
* Every window is shown when a session with several windows is restored.
* Closing a window during its slideshow or an animated image no longer crashes Geeqie.
* On Windows, the folder tree shows all drives instead of only one.
* The folder tree scrolls to the current folder when Geeqie starts.
* Memory use no longer grows with every photo shown. Each one left a copy of its whole file in memory.
* Choosing a folder to move or copy to no longer freezes Geeqie when the folder contains thousands of files.
* Opening a folder with tens of thousands of photos in subfolders, and leaving it again, no longer freezes Geeqie for minutes.
* Closing one of several windows no longer makes Geeqie crash now and then.
* Browsing long lists of photos no longer feels sluggish. Showing the next photo walked through the whole list many times.
* Folders on slow or network drives are read in the background, so the window keeps responding meanwhile.
* Renaming a file in the file list can no longer crash Geeqie when the edit box closes.

The changes are on the
[feature/random-sort](https://github.com/trugdoor-spec/geeqie_plus/commits/feature/random-sort)
branch. Everything below is from the original Geeqie project, and its links and
build badges lead there.

## About Geeqie

[![Build Status](https://github.com/BestImageViewer/geeqie/actions/workflows/check-build-actions.yml/badge.svg)](https://github.com/BestImageViewer/geeqie/actions/workflows/check-build-actions.yml)
[![AppImage Build Status](https://github.com/BestImageViewer/geeqie/actions/workflows/appimage-x86_64.yml/badge.svg)](https://github.com/BestImageViewer/geeqie/actions/workflows/appimage-x86_64.yml)
[![Windows Installer Build Status](https://github.com/BestImageViewer/geeqie/actions/workflows/windows-installer.yml/badge.svg)](https://github.com/BestImageViewer/geeqie/actions/workflows/windows-installer.yml)

Geeqie is a free, open-source image viewer and organizer for Linux, FreeBSD,
macOS and other Unix-like operating systems. A native 64-bit Windows version
is also available as a pre-release.

Browse folders without importing images into a database. Geeqie lets you
view RAW files, compare photos side by side, edit metadata, find duplicates
and search by location, keywords or visual similarity.

Geeqie is the successor to GQview.

## Releases

* [Latest stable release](https://github.com/BestImageViewer/geeqie/releases/latest)
* [Continuous build](https://github.com/BestImageViewer/geeqie/releases/tag/continuous)
  – pre-release builds, including the Windows installer.

For release notes, see the NEWS file in the installation folder or
[Geeqie News at GitHub](https://github.com/BestImageViewer/geeqie/blob/master/NEWS).

See also the [Geeqie ChangeLog](https://github.com/BestImageViewer/geeqie/commits/master/).

![Geeqie displaying a photo alongside a street map](https://raw.githubusercontent.com/BestImageViewer/geeqie-test-images/main/screenshots/Screenshot_2017-08-13_12-02-32_640x360.png)

## Features

Some features and plugins are unavailable in the Windows pre-release,
including recursive folder operations and the Resize plugin. See the
[Windows guide](https://github.com/BestImageViewer/geeqie/blob/master/doc/windows-port.md#windows-behavior-and-limitations) for details.

### Viewing and comparison

* Browse images with a single click. Automatic navigation to the next or previous folder is optional and disabled by default.
* View images full screen, play a slideshow or compare two or four images with synchronized zoom.
* Browse thumbnails in a grid or use Pan View to explore images by date or folder.
* Arrange docked or floating panels and customize the text and metadata displayed over images.
* Automatically rotate images using Exif orientation and apply embedded color profiles with a system or custom monitor profile.
* View stereoscopic JPS and MPO images as a single image, anaglyph, side-by-side pair, mirror pair or half-width side-by-side pair for 3D TVs.
* Preview video clips as thumbnails and play them in an external player.

Supported formats depend on the build configuration and installed libraries.
Geeqie can display images in ZIP and RAR archives and play animated GIF and WebP files.

#### Examples of supported file extensions

The following list includes all image, RAW, document and archive extensions defined in
[Geeqie’s default filters](https://github.com/BestImageViewer/geeqie/blob/master/src/filefilter.cc). Installed GdkPixbuf loaders
can add more formats.

* Images: APNG AVIF BMP CUR DDS EXR FIT FITS FTS GIF HEIC HEIF ICO JP2 JPE JPEG JPG JPS JXL MPO NPY ORA PBM PGM PNG PNM PPM PSD RAS SCR SVG TIF TIFF WEBP XBM XPM
* Camera RAW: 3FR ARW CR2 CR3 CRW DCR DNG ERF K25 KDC MEF MOS MRW NEF NRW ORF PEF R3D RAF RAW RW2 SR2 SRF SRW
* Documents: DJV DJVU PDF
* Archives: 7Z BZ2 CBR CBZ GZ LZA LZH RAR TAR TAR.BZ2 TAR.GZ TAR.XZ TBZ TGZ TXZ XZ ZIP
* Additional images (loader-dependent): ANI APM J2C J2K QIF QOI QTIF SVG.GZ SVGZ TARGA TGA WMF

### File management

* Organize images into collections and group related files such as JPEG, RAW and XMP files.
* Select multiple files to move, copy, delete, rename or drag and drop.
* Preview destinations and rename files automatically using a naming pattern when copying or moving them.
* Copy or move files to preset folders with one click and undo the operation if needed.
* Depending on the image format and installed tools, you can rotate images in 90-degree steps or flip them without losing quality. Open images in external editors such as GIMP and Inkscape.

### Metadata and maps

* Inspect Exif, IPTC and XMP metadata, color histograms, tags and ratings.
* Rate images and save custom tags and keywords in image files, sidecar files or directory metadata files.
* Apply metadata templates to multiple images, replacing, appending or clearing descriptions, headlines, copyright notices and other fields.
* Locate geotagged images on [OpenStreetMap](https://www.openstreetmap.org), see the camera direction when available and drag images onto the map to set coordinates.

### Searching

* Search by filename, size, age, dimensions, keywords, descriptions or visual similarity. Find geotagged images within a radius of a location.
* Find duplicates within a folder or across two folders by name, size, dimensions, content or visual similarity, even when images are rotated.

### Automation and plugins

* Control Geeqie remotely from other applications.
* Extend Geeqie with plugins and custom scripts using tools such as ImageMagick.
* Cache thumbnails and similarity data to speed up browsing and searches.

On Unix-like systems, run the following command to update the cache recursively
for a folder. You can schedule it with `cron` or `anacron`.

```sh
GQ_CACHE_MAINTENANCE=y geeqie --cache-maintenance=/path/to/images
```

## Documentation

* [User manual](https://www.geeqie.org/help/GuideIndex.html) ([PDF](https://www.geeqie.org/help-pdf/help.pdf))
* [Downloading, installing, and building](INSTALL.md)
* [Windows installation and development](https://github.com/BestImageViewer/geeqie/blob/master/doc/windows-port.md)
* [Testing](https://github.com/BestImageViewer/geeqie/blob/master/TESTING.md)
* [Coding style](https://github.com/BestImageViewer/geeqie/blob/master/CODING.md)
* [Developer notes](https://github.com/BestImageViewer/geeqie/blob/master/DEVELOPER-NOTES.md)
* [Translators](https://github.com/BestImageViewer/geeqie/blob/master/TRANSLATORS.md)
* [Code of conduct](https://github.com/BestImageViewer/geeqie/blob/master/CODE_OF_CONDUCT.md)

## Package and translation status

### Packages

[![Packaging status](https://repology.org/badge/tiny-repos/geeqie.svg)](https://repology.org/project/geeqie/versions)
[![latest packaged version(s)](https://repology.org/badge/latest-versions/geeqie.svg)](https://repology.org/project/geeqie/versions)

### Versions

![AppImage](https://img.shields.io/badge/AppImage-CI-blue)
![Arch](https://img.shields.io/archlinux/v/extra/x86_64/geeqie)
![Debian Stable](https://img.shields.io/debian/v/geeqie/trixie?label=debian%20stable)
![Debian Unstable](https://img.shields.io/debian/v/geeqie/sid?label=debian%20unstable)
![Flathub](https://img.shields.io/flathub/v/org.geeqie.Geeqie)
![Homebrew](https://img.shields.io/homebrew/v/geeqie)
![MacPorts](https://img.shields.io/macports/v/geeqie)
![Ubuntu](https://img.shields.io/ubuntu/v/geeqie)
![Snap](https://img.shields.io/snapcraft/v/geeqie/latest/edge)

### Translations

[![Languages](https://img.shields.io/badge/languages-38-blue)](https://github.com/BestImageViewer/geeqie/blob/master/po/LINGUAS)

## Contact

Please send any questions, problems or suggestions to the
[mailing list](mailto:geeqie@freelists.org) or open an issue on
[Geeqie at GitHub](https://github.com/BestImageViewer/geeqie/issues).

Unless you first subscribe to the mailing list, you will not receive automated
responses. Subscribe to the mailing list
[here](https://www.freelists.org/list/geeqie).

The project website is <https://www.geeqie.org/> and you will find the latest
sources in the [Geeqie repository](https://github.com/BestImageViewer/geeqie).

## Contributing

If you plan on making any major changes to the code that will be offered for
inclusion to the main source, please contact us first so that we can avoid
duplication of effort.

Known bugs are tracked in the
[Geeqie Bug Tracker](https://github.com/BestImageViewer/geeqie/issues).

## License

Geeqie is distributed under the [GNU General Public License](COPYING).
