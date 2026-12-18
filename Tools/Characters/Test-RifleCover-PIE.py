"""Run the arena cover scenarios with rifle NPCs and verify two bursts and a reload."""
from pathlib import Path
import runpy

runpy.run_path(str(Path(__file__).with_name("Test-PistolCover-PIE.py")), init_globals={"TEST_RIFLE_COVER": True})
