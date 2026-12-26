<!-- Everyday | image | Pictures, music and video | photo screenshot recorder paint video music sound volume microphone mp3 camera webcam film timer format -->
# Pictures, music and video

- [Image Viewer](run:images): look at pictures, turn, crop and correct them. The arrow keys go through the folder.
- [Paint](run:paint): draw with layers, shapes and text.
- [Screenshot](run:screenshot): the whole screen, a window or a part, with arrows, boxes and blurring. Print works everywhere.
- [Screen Recorder](run:recorder): records the screen with the sound of the computer, the microphone, or both.
- [Camera](run:camera): photos and films with a webcam.
- [Music](run:music): plays mp3, flac and wav from your folder Music, with playlists.
- [Video Player](run:video): plays avi with MJPEG pictures and MPEG-1 (mpg).

## Camera

The space bar takes the photo, or starts and stops the film. Photos go to the folder Pictures, films to Videos; the small picture at the bottom left opens the last one. The button at the top right has the size of the picture, a grid, and light and colours, as far as the camera lets them be changed. You see yourself as in a mirror; the photos show you as others see you.

While a program uses the camera or the microphone, a green symbol at the top of the screen says so.

## Other video formats

H.264, HEVC, VP9 and AV1 (mp4, mkv, webm) are not supported. On another computer you can convert a film like this:

```
ffmpeg -i film.mp4 -c:v mjpeg -q:v 4 -c:a pcm_s16le film.avi
```

## Sound

The keys for the volume work, and so does the slider behind the symbols at the top right. [Sound](run:settings%20sound) has the microphone and the sounds of the system.
