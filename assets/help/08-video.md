<!-- Apps | video | Vectra Video Studio | film movie video edit cut trim join title subtitle music effect speed transition export mp4 mkv mov avi gif voice convert -->
# Vectra Video Studio

Choose films, pictures and sounds with the large button, or drag them into the window. The files are never changed: the studio keeps a list of what shall be seen, and writes a new film when you choose **Write film**.

## The timeline

- **Clips** stand in the middle row, one after another. Drag one to move it. Drag its edges to leave out its beginning or its end.
- **Above them** lie titles, and pictures or films over the film. **Below** lie music and voices. Both can be moved and made longer or shorter.
- The **red line** is the moment you see. Click or drag above the rows to move it.
- The round button between two clips has ten ways to go from one to the next.
- **Voice** records you with the microphone while the film plays.

## The settings on the right

- **Clip**: speed from a quarter to four times (voices keep their pitch), turning, mirroring, and slow movements over the picture.
- **Look** and **Adjust**: the looks, colours and effects of [Vectra Image Studio](run:imgstudio), for every clip.
- **Sound**: volume, fading in and out, or without sound.
- **Next**: how the next clip comes.
- With nothing chosen: the shape of the film (16:9, 9:16, square, …), its speed and what is behind the pictures.

A title can be dragged in the picture; its corners change its size. The rolling *Credits* go from below to above.

## Keys

| Key | What it does |
|---|---|
| Space | play |
| Left, Right | one picture; with Shift one second |
| Up, Down | to the next cut |
| S | cut at the red line |
| Q, W | leave out what is before or after the line in this clip |
| T | a title |
| M | sound on or off |
| Del, Ctrl+D | delete, the same again |
| P | save this moment as a picture |
| + and -, Ctrl and the wheel | zoom the timeline |
| Ctrl+S, Ctrl+E | save the project, write the film |

## Kinds of files

Read: mp4, mov, mkv, webm, avi, mpg, wmv, flv, ts, 3gp and others, with H.264, HEVC, VP8, VP9, MPEG and more, but not AV1. Written: **mp4, mkv, mov** (H.264 and AAC), **avi**, **gif**, or only the sound as **m4a, wav, flac**. WebM and MP3 can be read, not written.

A film in Full HD needs less than 100 MB of memory. 4K films need more, because their pictures are four times as large.

## In the terminal

```
vidstudio --to mp4 --size 720p film.mkv
vidstudio --to mp4 --from 0:10 --until 1:05 film.mp4
vidstudio --to gif --until 3 film.mp4
vidstudio --to mp4 --fade 1 --music song.mp3 one.mp4 two.mp4 photo.jpg
vidstudio --help
```
