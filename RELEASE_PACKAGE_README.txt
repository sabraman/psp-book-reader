PSP-BookReader Release Package

Install:

1. Copy the included `PSP-BookReader` folder into `PSP/GAME/` on your Memory Stick.
2. Keep the `fonts/` directory next to `EBOOT.PBP`.
3. Put your `.epub` files in the app folder's `books/` directory.
4. Launch PSP-BookReader from the PSP Game menu.

Upgrading:

The app anchors `fonts/`, `books/`, and settings to the `EBOOT.PBP` folder when the loader supplies its path. If you previously kept books or fonts in another working directory, move them next to `EBOOT.PBP`. Progress files stored in the old location are not migrated automatically.

Included:

- `PSP-BookReader/EBOOT.PBP`
- `PSP-BookReader/books/` (empty)
- `PSP-BookReader/fonts/Inter-Regular.ttf`
- `PSP-BookReader/fonts/DroidSansFallback.ttf`
- `PSP-BookReader/fonts/LICENSE-Inter-OFL.txt`
- `PSP-BookReader/fonts/LICENSE-DroidSansFallback-Apache-2.0.txt`
