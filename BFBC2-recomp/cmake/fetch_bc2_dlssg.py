"""Reuse the existing verified Streamline download for DX12 and Vulkan NGX."""
import importlib.util
from pathlib import Path

spec = importlib.util.spec_from_file_location("bc2_streamline", Path(__file__).with_name("fetch_streamline.py"))
fetch = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fetch)
fetch.FILES = [entry for entry in fetch.FILES if entry[1] == "bin/nvngx_dlssg.dll"]
if len(fetch.FILES) != 1:
    raise SystemExit("Missing pinned DLSS-G runtime entry")
fetch.main()
