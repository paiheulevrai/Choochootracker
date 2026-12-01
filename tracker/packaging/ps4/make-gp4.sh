#!/bin/sh
# Writes an OpenOrbis gp4 project listing every file under a package root.
# create-gp4 takes a space separated list, which breaks on bundled file names
# containing spaces ("alf dance.cct"), so the XML is generated here instead.
#
# Usage: make-gp4.sh CONTENT_ID PACKAGE_ROOT OUTPUT.gp4
set -eu
content_id=$1
root=$2
out=$3

xml_escape() {
  sed -e 's/&/\&amp;/g' -e 's/</\&lt;/g' -e 's/>/\&gt;/g' -e 's/"/\&quot;/g'
}

# Emits the nested <dir> tree of the package root. Directories are sorted with
# "/" replaced by a control character so every parent directly precedes its
# children, then an awk stack opens and closes the tags.
emit_dirs() {
  (cd "$root" && find . -mindepth 1 -type d | sed 's|^\./||' | tr '/' '\001' | LC_ALL=C sort | tr '\001' '/') |
    xml_escape |
    awk '
      {
        n = split($0, parts, "/")
        while (depth >= n) { depth--; printf "%s</dir>\n", indent(depth + 2) }
        printf "%s<dir targ_name=\"%s\">\n", indent(n + 1), parts[n]
        depth = n
      }
      END { while (depth > 0) { depth--; printf "%s</dir>\n", indent(depth + 2) } }
      function indent(k,   i, r) { r = ""; for (i = 0; i < k; i++) r = r "\t"; return r }
    '
}

{
  cat <<HEADER
<?xml version="1.0"?>
<psproject xmlns:xsd="http://www.w3.org/2001/XMLSchema" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" fmt="gp4" version="1000">
	<volume>
		<volume_type>pkg_ps4_app</volume_type>
		<volume_id>PS4VOLUME</volume_id>
		<volume_ts>$(date '+%Y-%m-%d %H:%M:%S')</volume_ts>
		<package content_id="$content_id" passcode="00000000000000000000000000000000"
			storage_type="digital50" app_type="full" />
		<chunk_info chunk_count="1" scenario_count="1">
			<chunks>
				<chunk id="0" layer_no="0" label="Chunk #0" />
			</chunks>
			<scenarios default_id="0">
				<scenario id="0" type="sp" initial_chunk_count="1" label="Scenario #0">0</scenario>
			</scenarios>
		</chunk_info>
	</volume>
	<files img_no="0">
HEADER
  (cd "$root" && find . -type f ! -name '*.gp4' ! -name '*.pkg' | sed 's|^\./||' | LC_ALL=C sort) |
    while IFS= read -r path; do
      escaped=$(printf '%s' "$path" | xml_escape)
      printf '\t\t<file targ_path="%s" orig_path="%s" />\n' "$escaped" "$escaped"
    done
  cat <<FOOTER
	</files>
	<rootdir>
FOOTER
  emit_dirs
  cat <<FOOTER
	</rootdir>
</psproject>
FOOTER
} > "$out"
