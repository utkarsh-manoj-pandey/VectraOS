# Sources of other projects

This folder is empty in the repository. `python3 tools/fetch_sources.py` fills it: it downloads what VectraOS builds from, compares every file with the SHA-256 in [tools/sources.lock](../tools/sources.lock), and unpacks it here. Nothing is changed in the unpacked sources; settings are in [user/micro.mk](../user/micro.mk) and [user/user.mk](../user/user.mk).

What each part does and which licence it has: [docs/THIRD-PARTY.md](../docs/THIRD-PARTY.md).

To use a newer version, change its address in `tools/fetch_sources.py` and run `python3 tools/fetch_sources.py --relock NAME`.
