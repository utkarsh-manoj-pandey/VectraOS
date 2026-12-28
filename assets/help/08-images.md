<!-- Apps | image | Vectra Image Studio | photo picture edit crop resize filter effect text webp tiff gif icon convert retouch blur batch many -->
# Vectra Image Studio

Open a picture with **Open a picture**, drag it into the window, or choose **Open with** in Files. The original is never changed: the studio keeps a list of steps and writes a new file when you save.

## The tools on the left

- **Looks**: 24 finished looks with a preview of your picture. *Strength* makes them weaker. A look of your own can be kept with a name.
- **Adjust**: light, colours, curves and single colours. *Automatic* finds good values. Click the name of a value twice to set it back.
- **Effects**: oil, pencil, comic, dots and more; blur with a sharp place; glow, dark corners, grain. *Make one colour transparent* cuts out a plain background.
- **Crop**: shapes such as 16:9, turning, mirroring, straightening, falling lines of buildings and bent lenses. The frame may be larger than the picture.
- **Size**: width and height in the file, in pixels or percent.
- **Retouch**: click a spot, a wire or a scratch, and it is filled with what is around it.
- **Hide**: blur, blocks or a cover over names and faces. Drag over the place.
- **Text, Draw, Shapes, Picture**: each stays an object. Click it to move, scale, turn or change it.
- **Frame**: borders, an instant photo, round corners, film.
- **Layers**: everything that lies on the picture. The eye hides a layer.

## Keys

| Key | What it does |
|---|---|
| Ctrl+S | save as a new file |
| Ctrl+Z, Ctrl+Shift+Z | undo, redo |
| B | before and after |
| Mouse wheel, + and - | zoom |
| 0 | the whole picture |
| L A E C S R H T D O P F Y | the tools from top to bottom |

## File types

Opens PNG, JPEG, WebP, GIF, TIFF, BMP, ICO, SVG, PSD (its finished picture), TGA, PPM, QOI, WMF and EMF. Saves PNG, JPEG, WebP, GIF, TIFF, BMP, ICO, TGA, PPM and QOI.

## Many pictures at once

**Many at once** on the start page applies a look, a size, a signature and a file type to a whole list or folder. In the Terminal:

```
imgstudio --to webp --size 1600 --out Small/ Pictures/*.jpg
imgstudio --look "Golden hour" --to jpg Pictures/sea.png
```
