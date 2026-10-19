# Entry point for the PyInstaller-built htgettoken helper shipped inside
# FDP Browser.app (Contents/Helpers/htgettoken); see scripts/package-macos.sh.
import sys

from htgettoken import main

if __name__ == "__main__":
    sys.argv[0] = "htgettoken"
    sys.exit(main())
