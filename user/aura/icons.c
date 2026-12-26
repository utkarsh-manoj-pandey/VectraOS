// SPDX-License-Identifier: GPL-3.0-or-later
// Icons as vector paths on a 24x24 grid (SVG path syntax). Parts are separated by '|'; '!' in front fills instead of
// strokes.
#include "aura.h"

static const struct {
    const char *name, *d;
} ICONS[] = {
    { "bulb", "M9 17.500c0-2-3.500-3.500-3.500-8a6.500 6.500 0 0 1 13 0c0 4.500-3.500 6-3.500 8zM9.500 20.500h5" },
    { "car",
        "M4 16.500V13l2-5.500A1.500 1.500 0 0 1 7.500 6.500h9A1.500 1.500 0 0 1 18 7.500l2 5.500v3.500zM4 13h16M5.500 16.500V19M18.500 16.500V19M7.500 14.800h.1M16.500 14.800h.1" },
    { "cart", "M3 4h2.500l2.200 11h10l2-8H6.200M9 19.500h.1M16.500 19.500h.1" },
    { "cup",
        "M4.500 9H17v6a4.500 4.500 0 0 1-4.500 4.500H9A4.500 4.500 0 0 1 4.500 15zM17 10h1.500a2.500 2.500 0 0 1 0 5H17M8.500 3.500v2.500M12.500 3.500v2.500" },
    { "flame",
        "M12 3c1 3.500 5.500 5.500 5.500 11a5.500 5.500 0 0 1-11 0c0-2 .8-3.500 2-4.500 0 1.500.7 2.300 1.500 2.500C9.500 9 10.500 5.500 12 3z" },
    { "gift",
        "M4 9h16v3.500H4zM5.500 12.500h13V20h-13zM12 9v11M12 9C9 9 7.500 7.500 7.500 6S10.500 3.500 12 9zM12 9c3 0 4.500-1.500 4.500-3S13.500 3.500 12 9z" },
    { "hand",
        "M7.500 12V6.500a1.200 1.200 0 0 1 2.400 0V11M9.900 10.500V4.700a1.200 1.200 0 0 1 2.400 0v5.800M12.300 10.500V5.500a1.200 1.200 0 0 1 2.400 0V11M14.700 11V7.500a1.200 1.200 0 0 1 2.400 0V14c0 4-2 6.500-5.600 6.500-3 0-4.300-1.500-5.500-4l-1.600-3.200c-.6-1.500 1.200-2.300 2.100-1l1 1.700" },
    { "plane",
        "M10.500 13.500L3.500 11l1.500-1.500 7 .5L16.500 5.500c1-1 2.500-1.500 3-1s0 2-1 3L14 12l.5 7L13 20.500z" },
    { "sad",
        "M3 12a9 9 0 1 0 18 0a9 9 0 1 0-18 0M8 16.500s1.500-2.500 4-2.500 4 2.500 4 2.500M9 9.500h.1M15 9.500h.1" },
    { "snow",
        "M12 3v18M4.200 7.500l15.600 9M19.800 7.500l-15.600 9M9.500 4.500L12 7l2.500-2.500M9.500 19.500L12 17l2.500 2.500" },
    { "target", "M3 12a9 9 0 1 0 18 0a9 9 0 1 0-18 0M7.500 12a4.500 4.500 0 1 0 9 0a4.500 4.500 0 1 0-9 0M12 12h.1" },
    { "thumb-down",
        "M7 13V4H4v9zM7 13l4.500 7.500c1.500 0 2-1 2-2.200V15h5a1.800 1.800 0 0 0 1.700-2.200l-1.500-7A2 2 0 0 0 16.700 4H7" },
    { "thumb-up",
        "M7 11v9H4v-9zM7 11l4.500-7.500c1.500 0 2 1 2 2.200V9h5a1.800 1.800 0 0 1 1.700 2.200l-1.500 7A2 2 0 0 1 16.700 20H7" },
    { "trophy",
        "M7.500 4h9v6a4.500 4.500 0 0 1-9 0zM7.500 6H4c0 3 1.500 4.500 4 5M16.500 6H20c0 3-1.500 4.500-4 5M12 14.500V18M8.500 20.500h7M10 18h4" },
    { "umbrella", "M3.500 12a8.500 8.500 0 0 1 17 0zM12 3.500V2.500M12 12v6.500a2 2 0 0 1-4 0" },
    { "activity", "M3 12h4l3-8 4 16 3-8h4" },
    { "align-center", "M4 6h16M7 10h10M4 14h16M7 18h10" },
    { "align-justify", "M4 6h16M4 10h16M4 14h16M4 18h16" },
    { "align-left", "M4 6h16M4 10h10M4 14h16M4 18h10" },
    { "align-right", "M4 6h16M10 10h10M4 14h16M10 18h10" },
    { "archive", "M4 8h16v10a2 2 0 0 1-2 2H6a2 2 0 0 1-2-2zM3 4h18v4H3zM10 12h4" },
    { "arrow-down", "M12 5v14M6 13l6 6 6-6" },
    { "arrow-left", "M19 12H5M11 6l-6 6 6 6" },
    { "arrow-right", "M5 12h14M13 6l6 6-6 6" },
    { "arrow-up", "M12 19V5M6 11l6-6 6 6" },
    { "battery", "M4 8h13a2 2 0 0 1 2 2v4a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2v-4a2 2 0 0 1 2-2zM22 11v2" },
    { "bell", "M6 9a6 6 0 0 1 12 0c0 6 2.5 7 2.5 7h-17S6 15 6 9M10 20a2.2 2.2 0 0 0 4 0" },
    { "bell-off",
        "M8 5a6 6 0 0 1 10 4c0 3 .6 4.7 1.2 5.7M6.2 8Q6 14 3.500 16H16M10 20a2.200 2.200 0 0 0 4 0M4 4l16 16" },
    { "bluetooth", "M7 7l10 10-5 4V3l5 4L7 17" },
    { "bold", "M7 5h6a3.500 3.500 0 0 1 0 7H7zM7 12h7a3.500 3.500 0 0 1 0 7H7z" },
    { "book", "M5 4h12a2 2 0 0 1 2 2v14H7a2 2 0 0 1-2-2zM5 18a2 2 0 0 1 2-2h12M9 8h6" },
    { "bookmark", "M7 4h10a1 1 0 0 1 1 1v15l-6-4-6 4V5a1 1 0 0 1 1-1z" },
    { "brush",
        "M20 4c-5 2-9 6-10.500 9.500l2 2C15 14 19 9 20 4zM8 14.500c-2.500 0-3.500 2-3.500 4-.6.8-1.500 1-1.500 1 4 1 7.500-.5 7.500-3.500" },
    { "bucket",
        "M11 4l8 8-7 7a2 2 0 0 1-2.800 0L4 13.800a2 2 0 0 1 0-2.800zM5 12h13|!M20.500 15c1 1.500 1.500 2.300 1.500 3.200a1.500 1.500 0 0 1-3 0c0-.9.500-1.700 1.500-3.200z" },
    { "bug",
        "M8 8a4 4 0 0 1 8 0v1H8zM7 9h10v5a5 5 0 0 1-10 0zM12 10v9M3 13h4M17 13h4M4 7l3 3M20 7l-3 3M4 19l3-2.500M20 19l-3-2.500" },
    { "calculator",
        "M7 3h10a2 2 0 0 1 2 2v14a2 2 0 0 1-2 2H7a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2zM8.500 7h7v3h-7zM8.500 14h.1M12 14h.1M15.500 14h.1M8.500 17.500h.1M12 17.500h.1M15.500 17.500h.1" },
    { "calendar",
        "M5 5h14a1.500 1.500 0 0 1 1.500 1.500v12A1.500 1.500 0 0 1 19 20H5a1.500 1.500 0 0 1-1.500-1.500v-12A1.500 1.500 0 0 1 5 5zM3.500 10h17M8 3v4M16 3v4" },
    { "camera",
        "M4 7.500h3.500L9 5h6l1.500 2.500H20A1.500 1.500 0 0 1 21.500 9v9a1.500 1.500 0 0 1-1.500 1.500H4A1.500 1.500 0 0 1 2.500 18V9A1.500 1.500 0 0 1 4 7.500zM8.500 13a3.500 3.500 0 1 0 7 0a3.500 3.500 0 1 0-7 0" },
    { "chart", "M5 20V11M10 20V5M15 20v-7M20 20V8" },
    { "chart-line", "M4 4v16h16M7 15l4-5 3 3 5-7" },
    { "chart-pie", "M12 3.500a8.500 8.500 0 1 0 8.500 8.500H12zM15.500 3.500a8.500 8.500 0 0 1 5 5h-5z" },
    { "check", "M5 12.500l4.500 4.500L19 7" },
    { "check-circle", "M3 12a9 9 0 1 0 18 0a9 9 0 1 0-18 0M8 12.300l2.800 2.700L16 9.500" },
    { "chevron-down", "M6 9l6 6 6-6" },
    { "chevron-left", "M15 6l-6 6 6 6" },
    { "chevron-right", "M9 6l6 6-6 6" },
    { "chevron-up", "M6 15l6-6 6 6" },
    { "circle", "M4 12a8 8 0 1 0 16 0a8 8 0 1 0-16 0" },
    { "clock", "M3 12a9 9 0 1 0 18 0a9 9 0 1 0-18 0M12 7v5l3.500 2" },
    { "close", "M6 6l12 12M18 6L6 18" },
    { "cloud", "M7 18a4.500 4.500 0 0 1-.5-9 6 6 0 0 1 11.500 1.500A3.800 3.800 0 0 1 17.500 18z" },
    { "code", "M8 6l-6 6 6 6M16 6l6 6-6 6M13.500 5l-3 14" },
    { "columns", "M4 4h16v16H4zM12 4v16" },
    { "copy",
        "M9 9h9.500A1.500 1.500 0 0 1 20 10.500V19a1.500 1.500 0 0 1-1.500 1.500H10A1.500 1.500 0 0 1 8.500 19zM5.500 15.500A1.500 1.500 0 0 1 4 14V5.500A1.500 1.500 0 0 1 5.500 4H14a1.500 1.500 0 0 1 1.500 1.500" },
    { "cpu", "M6 6h12v12H6zM10 10h4v4h-4zM9 3v3M15 3v3M9 18v3M15 18v3M3 9h3M3 15h3M18 9h3M18 15h3" },
    { "crop", "M6 2v14a2 2 0 0 0 2 2h14M2 6h14a2 2 0 0 1 2 2v14" },
    { "cube", "M12 3l8 4.500v9L12 21l-8-4.500v-9zM4 7.500l8 4.500 8-4.500M12 12v9" },
    { "cursor", "M5 3l14 8-6 1.800L10 19z" },
    { "cut",
        "M6 9a2.500 2.500 0 1 0 0-5a2.500 2.500 0 0 0 0 5zM6 20a2.500 2.500 0 1 0 0-5a2.500 2.500 0 0 0 0 5zM8 8l12 11M8 16L20 5" },
    { "disk",
        "M5 4h14a1.500 1.500 0 0 1 1.500 1.500v13A1.500 1.500 0 0 1 19 20H5a1.500 1.500 0 0 1-1.500-1.500v-13A1.500 1.500 0 0 1 5 4zM3.500 14h17M7 17h.1M10 17h.1" },
    { "display",
        "M4 4h16a1.500 1.500 0 0 1 1.500 1.500v9A1.500 1.500 0 0 1 20 16H4a1.500 1.500 0 0 1-1.500-1.500v-9A1.500 1.500 0 0 1 4 4zM8.500 20h7M12 16v4" },
    { "download", "M12 4v11M7 11l5 5 5-5M4 20h16" },
    { "drop", "M12 3c4 4.800 6 8 6 11a6 6 0 0 1-12 0c0-3 2-6.200 6-11z" },
    { "edit", "M4 20l1-4.500L16.500 4a2 2 0 0 1 2.900 0l.6.6a2 2 0 0 1 0 2.900L8.500 19zM14.500 6l3.500 3.500" },
    { "eject", "M12 5l7 8H5zM5 18h14" },
    { "eraser",
        "M8 19l-4.500-4.500a1.500 1.500 0 0 1 0-2.100L12 4a1.500 1.500 0 0 1 2.100 0l5.900 5.900a1.500 1.500 0 0 1 0 2.100L13 19zM8 8l8 8M8 19h13" },
    { "ethernet", "M9 3h6v6H9zM3 15h6v6H3zM15 15h6v6h-6zM12 9v3M6 15v-3h12v3" },
    { "external",
        "M14 4h6v6M20 4l-9 9M18 14v4.500A1.500 1.500 0 0 1 16.500 20h-11A1.500 1.500 0 0 1 4 18.500v-11A1.500 1.500 0 0 1 5.500 6H10" },
    { "eye",
        "M2 12s3.500-6.500 10-6.500S22 12 22 12s-3.500 6.500-10 6.500S2 12 2 12zM9 12a3 3 0 1 0 6 0a3 3 0 1 0-6 0" },
    { "eye-off",
        "M9.500 5.800A9 9 0 0 1 12 5.500c6.500 0 10 6.500 10 6.500s-1 1.900-3 3.600M6 7.600C3.500 9.400 2 12 2 12s3.500 6.500 10 6.500a10 10 0 0 0 4-.8M10 10a3 3 0 0 0 4 4M4 4l16 16" },
    { "file",
        "M6 3h8l5 5v11.500a1.500 1.500 0 0 1-1.500 1.500h-11A1.500 1.500 0 0 1 5 19.500V4.500A1.500 1.500 0 0 1 6 3zM14 3v5h5" },
    { "file-plus",
        "M6 3h8l5 5v11.500a1.500 1.500 0 0 1-1.500 1.500h-11A1.500 1.500 0 0 1 5 19.500V4.500A1.500 1.500 0 0 1 6 3zM14 3v5h5M12 11.500v6M9 14.500h6" },
    { "file-text",
        "M6 3h8l5 5v11.500a1.500 1.500 0 0 1-1.500 1.500h-11A1.500 1.500 0 0 1 5 19.500V4.500A1.500 1.500 0 0 1 6 3zM14 3v5h5M8.500 13h7M8.500 16.500h5" },
    { "filter", "M3 5h18l-7 8.500V20l-4-2v-4.500z" },
    { "flag", "M5 21V4M5 4h13l-3 4 3 4H5" },
    { "elbow", "M4 6h8v12h8" },
    { "curve", "M4 18C14 18 10 6 20 6" },
    { "flip", "M12 3v18M9 7L3 18h6zM15 7l6 11h-6z" },
    { "flip-v", "M3 12h18M5 9V5.500a1 1 0 0 1 1.500-.9L19 9zM5 15v3.500a1 1 0 0 0 1.500.9L19 15z" },
    { "folder",
        "M3 6.500A1.500 1.500 0 0 1 4.500 5H9l2.500 2.500h8A1.500 1.500 0 0 1 21 9v9a1.500 1.500 0 0 1-1.500 1.500h-15A1.500 1.500 0 0 1 3 18z" },
    { "folder-open",
        "M3 18V6.500A1.500 1.500 0 0 1 4.500 5H9l2.500 2.500H18A1.500 1.500 0 0 1 19.500 9v1.500M3 18l2.500-7.500h16L19 18a2 2 0 0 1-1.900 1.500H4.500A1.500 1.500 0 0 1 3 18z" },
    { "folder-plus",
        "M3 6.500A1.500 1.500 0 0 1 4.500 5H9l2.500 2.500h8A1.500 1.500 0 0 1 21 9v9a1.500 1.500 0 0 1-1.500 1.500h-15A1.500 1.500 0 0 1 3 18zM12 10.500v6M9 13.500h6" },
    { "font", "M4 19L10 5h1l6 14M6.500 14h8M18 12v7" },
    { "fullscreen", "M4 9V4h5M20 9V4h-5M4 15v5h5M20 15v5h-5" },
    { "fullscreen-exit", "M9 4v5H4M15 4v5h5M9 20v-5H4M15 20v-5h5" },
    { "gamepad",
        "M7 7h10a5 5 0 0 1 4.800 6l-.8 4a2.500 2.500 0 0 1-4.500 1L15 16H9l-1.500 2A2.500 2.500 0 0 1 3 17l-.8-4A5 5 0 0 1 7 7zM8 10v3M6.500 11.500h3M15.500 10.500h.1M17.500 12.500h.1" },
    { "gear",
        "M9 12a3 3 0 1 0 6 0a3 3 0 1 0-6 0M10.300 3h3.400l.5 2.600 1.700 1 2.500-.9 1.700 3-2 1.700v2l2 1.700-1.700 3-2.500-.9-1.700 1-.5 2.600h-3.400l-.5-2.600-1.700-1-2.500.9-1.700-3 2-1.700v-2l-2-1.700 1.700-3 2.500.9 1.700-1z" },
    { "git", "M6 4v12M6 20a2 2 0 1 0 0-4a2 2 0 0 0 0 4zM18 8a2 2 0 1 0 0-4a2 2 0 0 0 0 4zM18 8c0 5-6 4-12 7" },
    { "globe", "M3 12a9 9 0 1 0 18 0a9 9 0 1 0-18 0M3 12h18M12 3c3 3 4 6 4 9s-1 6-4 9c-3-3-4-6-4-9s1-6 4-9z" },
    { "grid", "M4 4h6.500v6.500H4zM13.500 4H20v6.500h-6.500zM4 13.500h6.500V20H4zM13.500 13.500H20V20h-6.500z" },
    { "hammer", "M14 6l4 4M12.500 7.500L4 16l3 3 8.500-8.500M11 4c3-1.500 6-1 8 1l2.500 3-3 3L11 4z" },
    { "headphones",
        "M4 15v-2a8 8 0 0 1 16 0v2M4 15a2 2 0 0 1 2-2h1v7H6a2 2 0 0 1-2-2zM20 15a2 2 0 0 0-2-2h-1v7h1a2 2 0 0 0 2-2z" },
    { "heart",
        "M12 20S3.500 14.500 3.500 9A4.500 4.500 0 0 1 12 7a4.500 4.500 0 0 1 8.500 2c0 5.500-8.500 11-8.500 11z" },
    { "help",
        "M3 12a9 9 0 1 0 18 0a9 9 0 1 0-18 0M9.500 9.500a2.500 2.500 0 1 1 3.800 2.100c-.8.5-1.300 1-1.300 1.900M12 16.800v.1" },
    { "history", "M4 5v4.500h4.500M4.300 9.500A8.500 8.500 0 1 1 3.500 13M12 8v4.500l3 1.800" },
    { "home", "M4 11l8-7 8 7v8a1.500 1.500 0 0 1-1.500 1.500h-13A1.500 1.500 0 0 1 4 19zM9.500 20.500V14h5v6.500" },
    { "image",
        "M4.500 4h15A1.500 1.500 0 0 1 21 5.500v13a1.500 1.500 0 0 1-1.500 1.500h-15A1.500 1.500 0 0 1 3 18.500v-13A1.500 1.500 0 0 1 4.500 4zM3 16l5-5 4 4 3-3 6 6M15 8.500h.1" },
    { "indent", "M4 5h16M10 10h10M10 14h10M4 19h16M4 9l3 3-3 3" },
    { "info", "M3 12a9 9 0 1 0 18 0a9 9 0 1 0-18 0M12 11v5.500M12 7.500v.1" },
    { "install", "M12 3v10M8 9.500l4 4 4-4M5 15H3.500v5h17v-5H19M7 17.500h.1" },
    { "italic", "M10 5h8M6 19h8M14.500 5l-5 14" },
    { "key", "M4 16.500a3.500 3.500 0 1 0 7 0a3.500 3.500 0 1 0-7 0M10 14L20 4M16 8l3 3M13.500 10.500l2 2" },
    { "keyboard", "M3.500 6h17A1.500 1.500 0 0 1 22 7.500v9a1.500 1.500 0 0 1-1.500 1.500h-17A1.500 1.500 0 0 1 2 16.500v-9A1.500 1.500 0 0 1 3.500 6zM6 10h.1M10 10h.1M14 10h.1M18 10h.1M8 14.500h8" },
    { "layers", "M12 3l9 5-9 5-9-5zM3 12.500l9 5 9-5M3 16.500l9 5 9-5" },
    { "layout", "M4 4h16v16H4zM4 9h16M9.500 9v11" },
    { "leaf", "M20 4C10 4 5 8 5 13.500A5.500 5.500 0 0 0 10.500 19C16 19 20 14 20 4zM4 21c1-5 4-8.500 9-11" },
    { "link",
        "M10 14a4 4 0 0 0 5.700 0l3.200-3.200a4 4 0 0 0-5.700-5.700L12 6.300M14 10a4 4 0 0 0-5.700 0l-3.200 3.200a4 4 0 0 0 5.700 5.700l1.200-1.200" },
    { "list", "M9 6h12M9 12h12M9 18h12M4 6h.1M4 12h.1M4 18h.1" },
    { "list-check", "M4 6l1.500 1.500L8 5M4 13l1.500 1.500L8 12M11 6.500h9M11 13.500h9M11 19.500h9M4 19.500h3" },
    { "line-height", "M11 6h9M11 12h9M11 18h9M6 4v16M3.500 6.500L6 4l2.500 2.500M3.500 17.500L6 20l2.500-2.500" },
    { "strike",
        "M16.500 7.500C16 5.500 14.200 4.500 12 4.500c-2.500 0-4.500 1.200-4.500 3.500 0 1.500 1 2.500 2.500 3M4 12h16M14.500 13.500c1.500.6 2.500 1.400 2.500 2.700 0 2.300-2.300 3.300-5 3.300-2.500 0-4.500-1-5-3" },
    { "highlighter", "M13.500 4l6.500 6.500-7 6.500-6-6zM7 11l-2 5.500 2.500 2.500 5.500-2M3 21h7" },
    { "page-break", "M6 3v6h12V3M6 21v-6h12v6M3 12h2.500M9 12h2M13 12h2M18.500 12H21" },
    { "list-number", "M10 6h11M10 12h11M10 18h11M4 4l1.500-.5V8M3.500 14.500h3L4 17.800h2.800" },
    { "lock",
        "M6 11h12a1.500 1.500 0 0 1 1.500 1.500v6A1.500 1.500 0 0 1 18 20H6a1.500 1.500 0 0 1-1.500-1.500v-6A1.500 1.500 0 0 1 6 11zM8 11V8a4 4 0 0 1 8 0v3" },
    { "logout", "M10 4H6a1.500 1.500 0 0 0-1.500 1.500v13A1.500 1.500 0 0 0 6 20h4M15 8l4 4-4 4M19 12H9.500" },
    { "magnet", "M5 4h4v8a3 3 0 0 0 6 0V4h4v8a7 7 0 0 1-14 0zM5 8h4M15 8h4" },
    { "mail",
        "M4 5h16a1.500 1.500 0 0 1 1.500 1.500v11A1.500 1.500 0 0 1 20 19H4a1.500 1.500 0 0 1-1.500-1.500v-11A1.500 1.500 0 0 1 4 5zM3 6.500l9 7 9-7" },
    { "line", "M5.500 18.500l13-13" },
    { "maximize", "M5 5h14v14H5z" },
    { "memory", "M3 7h18v10H3zM7 10v4M11 10v4M15 10v4M6 17v3M10 17v3M14 17v3M18 17v3" },
    { "menu", "M4 7h16M4 12h16M4 17h16" },
    { "mic",
        "M12 3a3 3 0 0 1 3 3v5a3 3 0 0 1-6 0V6a3 3 0 0 1 3-3zM5.500 11a6.500 6.500 0 0 0 13 0M12 17.500V21M8.500 21h7" },
    { "mic-off",
        "M9 9V6a3 3 0 0 1 6 0v5M9 11a3 3 0 0 0 4.500 2.600M5.500 11a6.500 6.500 0 0 0 10.500 5M18.500 11a6.500 6.500 0 0 1-.6 2.700M12 17.500V21M8.500 21h7M4 4l16 16" },
    { "minus", "M5 12h14" },
    { "moon", "M20 14.500A8.500 8.500 0 1 1 9.500 4a7 7 0 0 0 10.500 10.500z" },
    { "more",
        "!M5 13.700a1.700 1.700 0 1 0 0-3.400a1.700 1.700 0 0 0 0 3.400zM12 13.700a1.700 1.700 0 1 0 0-3.400a1.700 1.700 0 0 0 0 3.400zM19 13.700a1.700 1.700 0 1 0 0-3.400a1.700 1.700 0 0 0 0 3.400z" },
    { "mouse", "M12 3a6 6 0 0 1 6 6v6a6 6 0 0 1-12 0V9a6 6 0 0 1 6-6zM12 3v7M6 10h12" },
    { "move", "M12 3v18M3 12h18M9 6l3-3 3 3M9 18l3 3 3-3M6 9l-3 3 3 3M18 9l3 3-3 3" },
    { "music",
        "M9 18V6l11-2v12M9 18a2.800 2.800 0 1 1-5.600 0a2.800 2.800 0 0 1 5.600 0zM20 16a2.800 2.800 0 1 1-5.600 0a2.800 2.800 0 0 1 5.600 0z" },
    { "next", "!M5 5l10 7-10 7zM16.500 5H19v14h-2.500z" },
    { "note",
        "M5.500 4h13A1.500 1.500 0 0 1 20 5.500V14l-6 6H5.500A1.500 1.500 0 0 1 4 18.500v-13A1.500 1.500 0 0 1 5.500 4zM14 20v-6h6M8 8.500h8M8 12h4" },
    { "outdent", "M4 5h16M10 10h10M10 14h10M4 19h16M7 9l-3 3 3 3" },
    { "package", "M12 3l8 4v10l-8 4-8-4V7zM4 7l8 4 8-4M12 11v10M8 5l8 4v3" },
    { "palette",
        "M12 3a9 9 0 1 0 0 18c1.500 0 2-1 1.700-2.200-.4-1.600.5-2.800 2.300-2.800h2c2 0 3-1.500 3-4 0-5-4-9-9-9zM7.500 11h.1M10.500 7.300h.1M15 7.500h.1M17.500 11h.1" },
    { "panel", "M4 4h16v16H4zM4 15.500h16M9 17.800h6" },
    { "paste",
        "M8.500 5H6.500A1.500 1.500 0 0 0 5 6.500v12A1.500 1.500 0 0 0 6.500 20h11a1.500 1.500 0 0 0 1.500-1.500v-12A1.500 1.500 0 0 0 17.500 5h-2M9 3.500h6V7H9zM9 12h6M9 15.500h4" },
    { "pause", "!M6.500 5h3.500v14H6.500zM14 5h3.500v14H14z" },
    { "phone",
        "M8 2.500h8A1.500 1.500 0 0 1 17.500 4v16a1.500 1.500 0 0 1-1.500 1.500H8A1.500 1.500 0 0 1 6.500 20V4A1.500 1.500 0 0 1 8 2.500zM11 18.500h2" },
    { "pin", "M9 3h6l-1 6 3.500 3.500H6.500L10 9zM12 12.500V21" },
    { "pipette", "M13 6l5 5M11.500 7.500l5 5-7.500 7.500H5v-4zM15 9l3-3a2 2 0 0 1 3-3 2 2 0 0 1-3 3" },
    { "play", "!M7 4.500v15l12.500-7.500z" },
    { "plus", "M12 5v14M5 12h14" },
    { "power", "M12 3v8M7 6.300a8 8 0 1 0 10 0" },
    { "present", "M3 4h18M4.500 4v11h15V4M12 15v3M8 21l4-3 4 3M8.500 11.500l2.500-3 2 2 2.500-3" },
    { "prev", "!M19 5L9 12l10 7zM5 5h2.500v14H5z" },
    { "printer",
        "M7 8V3h10v5M7 17H4.500A1.500 1.500 0 0 1 3 15.500v-6A1.500 1.500 0 0 1 4.500 8h15A1.500 1.500 0 0 1 21 9.500v6a1.500 1.500 0 0 1-1.500 1.500H17M7 14h10v7H7z" },
    { "puzzle",
        "M9 5a2 2 0 0 1 4 0v1h4a1 1 0 0 1 1 1v4h1a2 2 0 0 1 0 4h-1v4a1 1 0 0 1-1 1h-4v-1a2 2 0 0 0-4 0v1H5a1 1 0 0 1-1-1v-4h1a2 2 0 0 0 0-4H4V7a1 1 0 0 1 1-1h4z" },
    { "record", "M3 12a9 9 0 1 0 18 0a9 9 0 1 0-18 0|!M7.500 12a4.500 4.500 0 1 0 9 0a4.500 4.500 0 1 0-9 0" },
    { "redo", "M20 5v5h-5M19.500 10H9.500a5.500 5.500 0 0 0 0 11H13" },
    { "refresh",
        "M20 4v5h-5M4 20v-5h5M5 9.500A7.500 7.500 0 0 1 18.500 7L20 9M19 14.500A7.500 7.500 0 0 1 5.500 17L4 15" },
    { "repeat",
        "M17 2.500L20.500 6 17 9.500M3.500 11V8A2 2 0 0 1 5.500 6h15M7 21.500L3.500 18 7 14.500M20.500 13v3a2 2 0 0 1-2 2h-15" },
    { "restart", "M4 5v5h5M4.500 10A8 8 0 1 1 4 13.500" },
    { "restore", "M8 8V4.500h11.500V16H16M4.500 8H16v11.500H4.500z" },
    { "robot",
        "M6 8h12a2 2 0 0 1 2 2v7a2 2 0 0 1-2 2H6a2 2 0 0 1-2-2v-7a2 2 0 0 1 2-2zM12 8V4M12 4h.1M9 13h.1M15 13h.1M9.500 16h5" },
    { "rocket",
        "M9 15l-3-3c1.500-5 5-9 13-9 0 8-4 11.500-9 13zM6 12H3l2.500-4H9M12 18v3l4-2.500V15M5 16c-1.500 1-1.800 4-1.800 4.800.8 0 3.800-.3 4.800-1.800M14.500 9h.1" },
    { "rotate", "M20 5v5h-5M19.500 10A8 8 0 1 0 20 13.500" },
    { "rotate-left", "M4 4v5h5M4.600 9a8 8 0 1 1-.4 5" },
    { "rounded",
        "M8.500 4h7a4.500 4.500 0 0 1 4.500 4.500v7a4.500 4.500 0 0 1-4.500 4.500h-7A4.500 4.500 0 0 1 4 15.500v-7A4.500 4.500 0 0 1 8.500 4z" },
    { "ruler", "M3 15L15 3l6 6L9 21zM7 11l2 2M10 8l3 3M13 5l2 2" },
    { "save",
        "M5.500 4H16l4 4v10.500a1.500 1.500 0 0 1-1.500 1.500h-13A1.500 1.500 0 0 1 4 18.500v-13A1.500 1.500 0 0 1 5.500 4zM8 4v5h7V4M7.500 20v-6h9v6" },
    { "search", "M4 10.500a6.500 6.500 0 1 0 13 0a6.500 6.500 0 1 0-13 0M15.300 15.300L20.500 20.500" },
    { "select",
        "M4 8V5a1 1 0 0 1 1-1h3M16 4h3a1 1 0 0 1 1 1v3M20 16v3a1 1 0 0 1-1 1h-3M8 20H5a1 1 0 0 1-1-1v-3M11 4h2M11 20h2M4 11v2M20 11v2" },
    { "send", "M21 3L3 10l7 3 3 7zM10 13L21 3" },
    { "server", "M4 4h16v6H4zM4 14h16v6H4zM7.500 7h.1M7.500 17h.1" },
    { "share",
        "M18 8a2.500 2.500 0 1 0 0-5a2.500 2.500 0 0 0 0 5zM6 14.500a2.500 2.500 0 1 0 0-5a2.500 2.500 0 0 0 0 5zM18 21a2.500 2.500 0 1 0 0-5a2.500 2.500 0 0 0 0 5zM8.300 10.800l7.400-4M8.300 13.200l7.400 4" },
    { "shield", "M12 3l8 3v6c0 5-3.500 8-8 9.500C7.500 20 4 17 4 12V6zM8.500 12l2.500 2.500 4.500-5" },
    { "shuffle", "M3 7h4l10 10h4M3 17h4l3-3M14 10l3-3h4M18 4l3 3-3 3M18 14l3 3-3 3" },
    { "shapes", "M12 3l5 8H7zM3.500 13.500h7v7h-7zM13.500 17a3.500 3.500 0 1 0 7 0a3.500 3.500 0 1 0-7 0" },
    { "sidebar", "M4 4h16v16H4zM9.500 4v16" },
    { "sliders", "M4 7h9M17 7h3M4 17h3M11 17h9M13 7a2 2 0 1 0 4 0a2 2 0 1 0-4 0M7 17a2 2 0 1 0 4 0a2 2 0 1 0-4 0" },
    { "smile", "M3 12a9 9 0 1 0 18 0a9 9 0 1 0-18 0M8 14s1.500 2.500 4 2.500 4-2.500 4-2.500M9 9.500h.1M15 9.500h.1" },
    { "sort", "M7 5v14M3.500 15.500L7 19l3.500-3.500M13 6h8M13 11h6M13 16h4" },
    { "sparkle", "M12 3l2 6.500 6.500 2.500-6.500 2.500L12 21l-2-6.500L3.500 12 10 9.500z" },
    { "square", "M5 5h14v14H5z" },
    { "star", "M12 3.500l2.600 5.500 6 .8-4.400 4.200 1.100 6L12 17l-5.300 3 1.100-6L3.400 9.800l6-.8z" },
    { "star-fill",
        "!M12 3l2.800 5.900 6.400.9-4.700 4.500 1.200 6.400L12 17.600l-5.700 3.100 1.200-6.400L2.800 9.800l6.400-.9z" },
    { "stop", "!M6 6h12v12H6z" },
    { "sun",
        "M8 12a4 4 0 1 0 8 0a4 4 0 1 0-8 0M12 2.500v2M12 19.500v2M2.500 12h2M19.500 12h2M5.300 5.300l1.400 1.400M17.300 17.300l1.400 1.400M5.300 18.700l1.400-1.400M17.300 6.700l1.400-1.400" },
    { "table", "M4 4h16v16H4zM4 9.500h16M4 14.500h16M10 4v16" },
    { "tag",
        "M3 4.500V12l8.500 8.500a1.500 1.500 0 0 0 2.100 0l6.400-6.400a1.500 1.500 0 0 0 0-2.100L11.500 3.500H4zM7.500 8h.1" },
    { "terminal", "M5 7l5 5-5 5M12.500 17H19" },
    { "text", "M5 7.500V5h14v2.500M12 5v14M9 19h6" },
    { "text-cursor", "M9 4c2 0 3 1 3 2 0-1 1-2 3-2M9 20c2 0 3-1 3-2 0 1 1 2 3 2M12 6v12" },
    { "trash",
        "M4 6.500h16M9 6.500V4h6v2.500M6 6.500l1 13A1.500 1.500 0 0 0 8.500 21h7a1.500 1.500 0 0 0 1.500-1.500l1-13M10 11v6M14 11v6" },
    { "triangle", "M12 4l9 16H3z" },
    { "underline", "M7 4v7a5 5 0 0 0 10 0V4M5 20h14" },
    { "undo", "M4 5v5h5M4.500 10h10a5.500 5.500 0 0 1 0 11H11" },
    { "unlock",
        "M6 11h12a1.500 1.500 0 0 1 1.500 1.500v6A1.500 1.500 0 0 1 18 20H6a1.500 1.500 0 0 1-1.500-1.500v-6A1.500 1.500 0 0 1 6 11zM8 11V7.500a4 4 0 0 1 7.800-1" },
    { "upload", "M12 16V5M7 9l5-5 5 5M4 20h16" },
    { "usb",
        "M12 20V4M9.500 6.500L12 3.500l2.500 3M12 16l-5-3v-3M12 13l5-3V7.500M5.500 8.500h3v2h-3zM15.500 5.500h3v2h-3zM10.500 20.500h3" },
    { "user", "M8 8a4 4 0 1 0 8 0a4 4 0 1 0-8 0M4.500 20.500c0-4 3.200-6.500 7.500-6.500s7.500 2.500 7.500 6.500" },
    { "users",
        "M5.500 8a3.500 3.500 0 1 0 7 0a3.500 3.500 0 1 0-7 0M2.500 19.500c0-3.500 2.700-5.500 6.500-5.500s6.500 2 6.500 5.500M15 4.800a3.500 3.500 0 0 1 0 6.400M18 14.500c2.200.7 3.500 2.300 3.500 5" },
    { "video",
        "M4 6h10.500A1.500 1.500 0 0 1 16 7.500v9a1.500 1.500 0 0 1-1.500 1.500H4a1.500 1.500 0 0 1-1.500-1.500v-9A1.500 1.500 0 0 1 4 6zM16 10.500l5.500-3v9l-5.500-3z" },
    { "volume", "M4 9.500h3.500L12 5.500v13l-4.500-4H4zM15.500 9a4.500 4.500 0 0 1 0 6M18 6.500a8 8 0 0 1 0 11" },
    { "volume-low", "M4 9.500h3.500L12 5.500v13l-4.500-4H4zM15.500 9a4.500 4.500 0 0 1 0 6" },
    { "volume-mute", "M4 9.500h3.500L12 5.500v13l-4.500-4H4zM16 9.500l5 5M21 9.500l-5 5" },
    { "wallpaper", "M4 5h16v14H4zM4 16l4.500-4.500L12 15l3-3 5 5M9 8.500h.1" },
    { "wand", "M4 20L15 9M17 7l1-1M14 4v2M20 10h-2M19 5l-1 1M14 10l1 1M18 13v2M9 4v2M8 5h2" },
    { "warning", "M12 4l9.500 16h-19zM12 10v4.500M12 17.300v.1" },
    { "wifi", "M2.500 9a14 14 0 0 1 19 0M5.500 12.500a9.500 9.500 0 0 1 13 0M8.500 16a5 5 0 0 1 7 0M12 19.500h.1" },
    { "wifi-off",
        "M2.500 9a14 14 0 0 1 5-3M11 5.200A14 14 0 0 1 21.500 9M5.500 12.500a9.500 9.500 0 0 1 4-2.300M15 11a9.500 9.500 0 0 1 3.500 1.500M8.500 16a5 5 0 0 1 7 0M12 19.500h.1M4 4l16 16" },
    { "borders", "M4 4h16v16H4zM12 4v16M4 12h16" },
    { "merge", "M4 5h16v14H4zM6.500 12h4M17.500 12h-4M8.500 10l2 2-2 2M15.500 10l-2 2 2 2" },
    { "sigma", "M17.500 7.500V5h-11l6 7-6 7h11v-2.500" },
    { "percent",
        "M18 6L6 18M5 7.500a2.300 2.300 0 1 0 4.600 0a2.300 2.300 0 1 0-4.600 0M14.400 16.500a2.300 2.300 0 1 0 4.600 0a2.300 2.300 0 1 0-4.600 0" },
    { "decimal-less", "M5 10.500h.1M9 6a2 2 0 0 1 4 0v2.500a2 2 0 0 1-4 0zM19 17H8M11 14l-3 3 3 3" },
    { "decimal-more",
        "M3.500 10.500h.1M7 6a2 2 0 0 1 4 0v2.500a2 2 0 0 1-4 0zM14.500 6a2 2 0 0 1 4 0v2.500a2 2 0 0 1-4 0zM6 17h11M14 14l3 3-3 3" },
    { "align-top", "M4 4.500h16M12 20V8.500M8.500 12L12 8.500l3.500 3.500" },
    { "align-middle", "M4 12h16M12 2.500v6M9.500 6L12 8.500 14.500 6M12 21.500v-6M9.500 18l2.500-2.500 2.500 2.500" },
    { "align-bottom", "M4 19.500h16M12 4v11.500M8.500 12l3.500 3.500 3.500-3.500" },
    { "chart-bar", "M4 5h10M4 10h15M4 15h7M4 20h12" },
    { "chart-area", "M4 19.500v-7l5-5 4 4 7-6.500v14.500zM4 16l5-4 4 3.500 7-5" },
    { "chart-donut",
        "M3.500 12a8.500 8.500 0 1 0 17 0a8.500 8.500 0 1 0-17 0M8.500 12a3.500 3.500 0 1 0 7 0a3.500 3.500 0 1 0-7 0M12 3.500v5M15 13.800l4.500 2.500" },
    { "chart-points", "M4 4v16h16M9 15.500h.1M11.500 10h.1M15.500 13h.1M18 7h.1" },
    { "window", "M4 5h16v14H4zM4 9h16M6.500 7h.1M9 7h.1" },
    { "wrap", "M4 6h16M4 12h13a3 3 0 0 1 0 6h-4M15 15.500L12.500 18l2.500 2.500M4 18h5" },
    { "zap", "M13 3L5 13.500h6L10 21l9-11h-6.500z" },
    { "zoom-in",
        "M4 10.500a6.500 6.500 0 1 0 13 0a6.500 6.500 0 1 0-13 0M15.300 15.300L20.500 20.500M10.500 7.500v6M7.500 10.500h6" },
    { "zoom-out",
        "M4 10.500a6.500 6.500 0 1 0 13 0a6.500 6.500 0 1 0-13 0M15.300 15.300L20.500 20.500M7.500 10.500h6" },
    // glyphs that only the app icons use
    { "g-veil",
        "M4 9.500C7 6 17 6 20 9.500c0 4-2 7-5 7-1.500 0-2-1.500-3-1.500s-1.500 1.500-3 1.500c-3 0-5-3-5-7z|!M7 11.200c1-.9 2.700-.9 3.500 0-.8.9-2.500.9-3.500 0zM13.500 11.200c.8-.9 2.500-.9 3.500 0-1 .9-2.700.9-3.500 0z" },
    { "g-forge", "M8 7l-5 5 5 5M16 7l5 5-5 5|!M13.700 4l-4.400 9h3l-1.800 7 4.900-9.500h-3.100z" },
    { "g-sheet", "M5 5h14v14H5zM5 9.700h14M5 14.300h14M10 5v14" },
    { "g-writer", "M6 6h12M6 10h12M6 14h12M6 18h7" },
    { "g-shot",
        "M4 8V5.500A1.500 1.500 0 0 1 5.500 4H8M16 4h2.500A1.500 1.500 0 0 1 20 5.500V8M20 16v2.500a1.500 1.500 0 0 1-1.500 1.500H16M8 20H5.500A1.500 1.500 0 0 1 4 18.500V16M9 12a3 3 0 1 0 6 0a3 3 0 1 0-6 0" },
    { "g-2048", "M4 4h7v7H4zM13 4h7v7h-7zM4 13h7v7H4z|!M13 13h7v7h-7z" },
    { "g-mine",
        "M7 12a5 5 0 1 0 10 0a5 5 0 1 0-10 0M12 4v3M12 17v3M4 12h3M17 12h3M6.500 6.500l2 2M15.500 15.500l2 2M6.500 17.500l2-2M15.500 8.500l2-2" },
    { "g-snake", "M4 17h5a3 3 0 0 0 0-6H8a3 3 0 0 1 0-6h9a3 3 0 0 1 3 3v0M20 8h.1" },
};
const char *icon_name(int i) { return i >= 0 && i < LEN(ICONS) ? ICONS[i].name : NULL; }

bool icon_exists(const char *n) {
    for (int i = 0; i < LEN(ICONS); i++)
        if (!strcmp(ICONS[i].name, n)) return true;
    return false;
}

static void icon_w(struct canvas *c, const char *name, struct rect r, color col, float width) {
    const char *d = NULL;
    for (int lo = 0; lo < LEN(ICONS) && !d; lo++)
        if (!strcmp(ICONS[lo].name, name)) d = ICONS[lo].d;
    if (!d) d = "M5 5h14v14H5zM9 9l6 6M15 9l-6 6";
    float s = MIN(r.w, r.h), k = s / 24, x = r.x + (r.w - s) / 2, y = r.y + (r.h - s) / 2;
    char part[1024];
    while (*d) {
        int n = strcspn(d, "|");
        snprintf(part, sizeof(part), "%.*s", n, d);
        bool f = *part == '!';
        p_begin(c);
        p_svg(part + f, x, y, k);
        if (f) p_fill(col);
        else p_stroke(width * k, col);
        d += n;
        if (*d) d++;
    }
}

void icon(struct canvas *c, const char *name, struct rect r, color col) {
    icon_w(c, name, r, col, MIN(r.w, r.h) < 15 ? 2.1f : 1.75f);
}

void logo(struct canvas *c, struct rect r, color a, color b) {
    float s = MIN(r.w, r.h), k = s / 100, x = r.x + (r.w - s) / 2, y = r.y + (r.h - s) / 2;
    p_begin(c);
    p_svg("M8 14L30.5 14 48.6 58.5 48.6 95 41.5 95z", x, y, k);
    p_fill(a);
    p_begin(c);
    p_svg("M92 14L69.5 14 51.4 58.5 51.4 95 58.5 95z", x, y, k);
    p_fill(b);
}

// ---- app icons ----------------------------------------------------------------------------------
static const struct {
    const char *app, *glyph;
    u32 a, b;
} LOOK[] = {
    { "files", "folder", 0x3FA9FF, 0x2563EB },
    { "browser", "g-veil", 0x8B5CF6, 0x06B6D4 },
    { "terminal", "terminal", 0x3B4252, 0x11151E },
    { "editor", "g-forge", 0xFF8A3D, 0xE0304F },
    { "writer", "g-writer", 0x5AA9FF, 0x2B5BE0 },
    { "sheets", "g-sheet", 0x4ADE80, 0x0E9F5B },
    { "slides", "present", 0xFFB347, 0xF0593B },
    { "settings", "gear", 0x9AA5B8, 0x566074 },
    { "calculator", "calculator", 0x5B6478, 0x262B38 },
    { "monitor", "activity", 0x2DD4BF, 0x0B7C8C },
    { "screenshot", "g-shot", 0xF472B6, 0xB23BD9 },
    { "recorder", "record", 0xFF6B6B, 0xC81E3A },
    { "images", "image", 0x38D6C3, 0x3B82F6 },
    { "video", "play", 0xFB7185, 0x8B2FC9 },
    { "music", "music", 0xFF7AB8, 0xE8364F },
    { "camera", "camera", 0x7C8AA5, 0x2F3A52 },
    { "installer", "install", 0x7C5CFF, 0x00C2D4 },
    { "disks", "disk", 0x8FA3C0, 0x47597A },
    { "welcome", "sparkle", 0x7C5CFF, 0x00C2D4 },
    { "notes", "note", 0xFFD84D, 0xF5A524 },
    { "paint", "palette", 0xF59E0B, 0xEC4899 },
    { "clock", "clock", 0x6366F1, 0x312E81 },
    { "calendar", "calendar", 0xFF7B72, 0xDC2E45 },
    { "archiver", "archive", 0xC08457, 0x8A5A34 },
    { "g2048", "g-2048", 0xF7B955, 0xE07B39 },
    { "mines", "g-mine", 0x94A3B8, 0x475569 },
    { "snake", "g-snake", 0x86EFAC, 0x16A34A },
    { "languages", "code", 0x34D399, 0x2563EB },
    { "help", "help", 0x60A5FA, 0x4F46E5 },
    { "launcher", "grid", 0x7C5CFF, 0x4A78FF },
    { "trash", "trash", 0xA3AFC2, 0x64708A },
};

static int look(const char *app) {
    for (int i = 0; i < LEN(LOOK); i++)
        if (!strcmp(LOOK[i].app, app)) return i;
    return -1;
}

static void app_icon_draw(struct canvas *c, const char *app, struct rect r) {
    int k = look(app);
    u32 a = RGB(k >= 0 ? LOOK[k].a : 0x8B95A7), b = RGB(k >= 0 ? LOOK[k].b : 0x4B5567);
    const char *g = k >= 0 ? LOOK[k].glyph : icon_exists(app) ? app : "window";
    bool own = !strcmp(app, "welcome") || !strcmp(app, "installer") || !strcmp(app, "launcher");
    float s = MIN(r.w, r.h), d = s * 0.92f;
    struct rect q = center(r, d, d), in = center(r, s * 0.54f, s * 0.54f);
    color fg = RGB(0xFFFFFF), white = RGB(0xFFFFFF);
    int th = 0;
    while (icon_themes[th] && strcmp(icon_themes[th], P.icons)) th++;
    switch (icon_themes[th] ? th : 0) {
    default:
    case 0:
        shadow(c, inset(q, s * 0.03f), s * 0.2f, s * 0.12f, s * 0.04f, 0x50000000);
        squircle(c, q, 5, a, b);
        {
            p_begin(c);
            p_svg("M3 9.500C3 5 5 3 9.500 3h5C19 3 21 5 21 9.500 16 12 8 12 3 9.500z", q.x, q.y, d / 24);
            p_fill_grad(0x38FFFFFF, 0x06FFFFFF, q.x, q.y, q.x, q.y + d / 2);
        }
        break;
    case 1:
        shadow(c, inset(q, s * 0.03f), s * 0.5f, s * 0.12f, s * 0.04f, 0x50000000);
        squircle(c, q, 2, a, b);
        in = center(r, s * 0.5f, s * 0.5f);
        break;
    case 2: round_fill(c, q, s * 0.2f, mix(a, b, 0.45f)); break;
    case 3:
        fg = T.dark ? white : RGB(0x1E2430);
        if (k >= 0) fg = mix(a, T.dark ? white : b, 0.35f);
        in = center(r, s * 0.8f, s * 0.8f);
        break;
    case 4:
        round_fill(c, q, s * 0.26f, T.dark ? RGB(0x2A2F3A) : RGB(0xF3F5F9));
        round_line(c, q, s * 0.26f, 1, T.dark ? 0x22FFFFFF : 0x18000000);
        fg = T.dark ? RGB(0xE8ECF4) : RGB(0x2A3140);
        break;
    case 5:
        squircle(c, q, 5, mix(a, white, 0.72f), mix(b, white, 0.62f));
        fg = mix(b, RGB(0x101828), 0.15f);
        break;
    case 6:
        squircle(c, q, 5, RGB(0x161A26), RGB(0x05070D));
        round_line(c, inset(q, s * 0.02f), s * 0.24f, MAX(1, s * 0.03f), alpha(a, 0.85f));
        icon_w(c, g, in, alpha(a, 0.28f), 5);
        fg = mix(a, white, 0.45f);
        break;
    case 7:
        shadow(c, inset(q, s * 0.03f), s * 0.18f, s * 0.14f, s * 0.05f, 0x48000000);
        round_grad(c, q, s * 0.18f, RGB(0xFFFFFF), RGB(0xEDEFF4));
        fg = mix(a, b, 0.5f);
        break;
    }
    if (own && th != 3) logo(c, center(r, s * 0.56f, s * 0.56f), alpha(fg, 0.62f), fg);
    else icon_w(c, g, in, fg, 2.0f);
}

static struct {
    char name[40];
    int px;
    u32 look;
    struct image *m;
} icache[96];

static int inext;

static void cached(struct canvas *c, const char *key, struct rect r,
    void (*draw)(struct canvas *, const char *, struct rect), const char *arg) {
    int px = (int)(MIN(r.w, r.h) * c->s + 0.5f);
    if (px < 1) return;
    if (px > 300) {
        draw(c, arg, r);
        return;
    }
    u32 lk = 5381;
    for (const char *s = P.icons; *s; s++) lk = lk * 33 + *s;
    lk = lk * 33 + (T.dark ? 1 : 0);
    lk = lk * 33 + T.accent;
    int i = 0;
    while (i < LEN(icache) &&
        !(icache[i].m && icache[i].px == px && icache[i].look == lk && !strncmp(icache[i].name, key, 39)))
        i++;
    if (i == LEN(icache)) {
        i = inext++ % LEN(icache);
        image_free(icache[i].m);
        icache[i].m = image_new(px, px);
        snprintf(icache[i].name, 40, "%s", key);
        icache[i].px = px;
        icache[i].look = lk;
        struct canvas t = image_canvas(icache[i].m, 1);
        draw(&t, arg, R(0, 0, px, px));
    }
    struct rect q = center(r, px / c->s, px / c->s);
    struct box b = to_px(c, q);
    blit(c, icache[i].m->px, px, px, px, b.x0, b.y0, 255);
}

void app_icon(struct canvas *c, const char *app, struct rect r) { cached(c, app, r, app_icon_draw, app); }

// ---- file icons ---------------------------------------------------------------------------------
static const struct {
    const char *ext, *glyph;
    u32 col;
} KIND[] = {
    { "png jpg jpeg gif bmp tga ppm webp svg ico", "image", 0x14B8A6 },
    { "mp4 mkv avi mpg mpeg mov webm m1v", "play", 0xA855F7 },
    { "mp3 flac wav ogg m4a aac", "music", 0xEC4899 },
    { "zip tar gz tgz bz2 xz 7z rar zst", "archive", 0xB07B4F },
    { "pdf", "file-text", 0xEF4444 },
    { "docx doc odt rtf vdoc", "g-writer", 0x3B82F6 },
    { "xlsx xls ods csv tsv ", "g-sheet", 0x22A95A },
    { "pptx ppt odp", "present", 0xF97316 },
    { "c h cc cpp hpp cxx rs go py java js mjs ts jsx tsx rb php pl lua sh bash zsh html htm css json xml yaml yml toml sql kt swift cs r mk cmake asm s",
        "code", 0xF59E0B },
    { "txt md log conf ini cfg", "align-left", 0x64748B },
    { "img iso bin", "disk", 0x64748B },
    { "ttf otf", "font", 0x64748B },
};

// the colours people know the languages by
static const struct {
    const char *ext, *abbr;
    u32 col;
} CODE[] = {
    { "c h", "C", 0x4C7BF3 },
    { "cpp cc cxx hpp hh", "C++", 0x2F6BD8 },
    { "rs", "RS", 0xC2572B },
    { "go", "GO", 0x00A7CC },
    { "py pyw", "PY", 0x3776AB },
    { "java jar", "JAVA", 0xE0701A },
    { "js mjs cjs jsx", "JS", 0xD9A400 },
    { "ts tsx mts", "TS", 0x3178C6 },
    { "rb", "RB", 0xCC342D },
    { "php", "PHP", 0x777BB4 },
    { "pl pm", "PL", 0x5A6CB0 },
    { "lua", "LUA", 0x4A56C8 },
    { "sh bash zsh", "SH", 0x3F9A3A },
    { "html htm", "HTML", 0xE44D26 },
    { "css scss", "CSS", 0x8A4FD0 },
    { "json", "JSON", 0x8A8F3C },
    { "xml", "XML", 0x0E8A6E },
    { "yml yaml toml", "CONF", 0x9A6B4F },
    { "sql", "SQL", 0x0B7A93 },
    { "kt", "KT", 0xA05BE0 },
    { "swift", "SW", 0xF05138 },
    { "cs", "C#", 0x7B3FA0 },
    { "r", "R", 0x2A6DB5 },
    { "mk cmake", "MAKE", 0x6E7A45 },
    { "asm s", "ASM", 0x7A6A55 },
};

color code_color(const char *path, const char **abbr) {
    for (int i = 0; i < LEN(CODE); i++)
        if (ext_in(path, CODE[i].ext)) {
            if (abbr) *abbr = CODE[i].abbr;
            return RGB(CODE[i].col);
        }
    return 0;
}

static void folder_draw(struct canvas *c, const char *p, struct rect r) {
    (void)p;
    float k = MIN(r.w, r.h) / 48, x = r.x + (r.w - 48 * k) / 2, y = r.y + (r.h - 48 * k) / 2;
    color a = T.accent;
    p_begin(c);
    p_svg(
        "M4 13a4 4 0 0 1 4-4h10.500a4 4 0 0 1 2.900 1.200L24.500 13H40a4 4 0 0 1 4 4v18a4 4 0 0 1-4 4H8a4 4 0 0 1-4-4z",
        x, y, k);
    p_fill_grad(mix(a, RGB(0), 0.12f), mix(a, RGB(0), 0.28f), x, y, x, y + 48 * k);
    p_begin(c);
    p_svg("M4 21a3.500 3.500 0 0 1 3.500-3.500h33A3.500 3.500 0 0 1 44 21v14a4 4 0 0 1-4 4H8a4 4 0 0 1-4-4z", x, y, k);
    p_fill_grad(mix(a, RGB(0xFFFFFF), 0.34f), mix(a, RGB(0xFFFFFF), 0.06f), x, y + 17 * k, x, y + 40 * k);
    const char *n = strrchr(p, '/');
    n = n ? n + 1 : p;
    static const char *const sp[][2] = { { "Desktop", "display" }, { "Documents", "file-text" },
        { "Downloads", "download" }, { "Music", "music" }, { "Pictures", "image" }, { "Videos", "video" },
        { "Projects", "code" }, { ".Trash", "trash" } };
    for (int i = 0; i < LEN(sp); i++)
        if (!strcmp(n, sp[i][0])) icon_w(c, sp[i][1], R(x + 17 * k, y + 21 * k, 14 * k, 14 * k), 0xB0FFFFFF, 2.2f);
}

static void file_draw(struct canvas *c, const char *p, struct rect r) {
    float k = MIN(r.w, r.h) / 48, x = r.x + (r.w - 48 * k) / 2, y = r.y + (r.h - 48 * k) / 2;
    const char *g = NULL;
    color col = RGB(0x7B8799);
    for (int i = 0; i < LEN(KIND) && !g; i++)
        if (ext_in(p, KIND[i].ext)) {
            g = KIND[i].glyph;
            col = RGB(KIND[i].col);
        }
    shadow(c, R(x + 9 * k, y + 5 * k, 30 * k, 38 * k), 4 * k, 4 * k, k, 0x40000000);
    p_begin(c);
    p_svg("M9 8a4 4 0 0 1 4-4h15.500L39 14.500V40a4 4 0 0 1-4 4H13a4 4 0 0 1-4-4z", x, y, k);
    p_fill_grad(T.dark ? RGB(0xF7F9FD) : RGB(0xFFFFFF), T.dark ? RGB(0xD9DFEA) : RGB(0xEEF1F6), x, y, x, y + 48 * k);
    p_begin(c);
    p_svg("M28.500 4L39 14.500h-8a2.500 2.500 0 0 1-2.500-2.500z", x, y, k);
    p_fill(mix(col, RGB(0xFFFFFF), 0.45f));
    const char *ab = NULL;
    color cc = code_color(p, &ab);
    if (cc) col = cc;
    if (cc && k * c->s > 0.85f) {
        struct rect b = R(x + 5 * k, y + 23 * k, 38 * k, 15 * k);
        round_fill(c, b, 3.5f * k, col);
        text_in(c, b, A_CENTER, F_BOLD, 10.5f * k, ab, RGB(0xFFFFFF));
        return;
    }
    icon_w(c, g ? g : "align-left", R(x + 14.500f * k, y + 19 * k, 19 * k, 19 * k), col, 2.1f);
}

void file_icon(struct canvas *c, const char *path, bool dir, struct rect r) {
    const char *n = strrchr(path, '/');
    n = n ? n + 1 : path;
    if (dir) cached(c, sfmt("/dir/%s", n), r, folder_draw, n);
    else cached(c, sfmt("/ext/%s", file_ext(path)), r, file_draw, path);
}
