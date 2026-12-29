# rd280ug-cli

Control BenQ RD280UG monitor settings from the command line.

[中文说明](README.zh.md)

This tool talks to the BenQ RD280UG over DDC/CI. It can switch the rear MoonHalo light and the Coding Dark / Light color modes.

## Why this exists

BenQ already provides Display Pilot 2, but it has to be launched every time, and the interface exposes far more controls than I need. This project keeps only the few actions I use most often, and puts them behind a command-line tool. Combined with Alfred, those actions are faster to trigger.

## Before use

Turn on DDC/CI in the monitor menu: **System → Advanced → DDC/CI → ON**.

## Build

```bash
make
```

## Usage

```bash
./moonhalo                 # toggle MoonHalo
./moonhalo toggle
./moonhalo on
./moonhalo off
./moonhalo auto
./moonhalo status

./moonhalo theme           # toggle Coding Dark / Light
./moonhalo dark
./moonhalo light
./moonhalo theme-status
```

Successful commands print the resulting state, such as `on`, `off`, `auto`, `dark`, or `light`.

If the current color mode is not Dark or Light, `theme` switches to Dark.

## Alfred

Alfred workflows need the Powerpack. Create your own workflow instead of importing a shared one, because the `moonhalo` path is different on each machine.

1. Open Alfred Preferences → Workflows, then create a blank workflow.
2. Add **Inputs → Script Filter**:
   - Keyword: `rd280`
   - Enable **with space**
   - Argument: **Argument Optional**
   - Language: `/bin/bash`
   - Enable **with input as {query}**
3. Paste this Script Filter script. Replace `/path/to/moonhalo` with the real path of your built binary:

```bash
query="{query}"
commands="toggle on off auto status theme dark light theme-status"

if [ -z "$query" ]; then
  items=""
  for cmd in $commands; do
    items="$items{\"title\":\"$cmd\",\"subtitle\":\"moonhalo $cmd\",\"arg\":\"$cmd\",\"valid\":true},"
  done
  items="${items%,}"
  printf '{"items":[%s]}' "$items"
  exit 0
fi

matched=""
for cmd in $commands; do
  case "$cmd" in
    "$query"*) matched="$matched $cmd" ;;
  esac
done

if [ -z "$matched" ]; then
  printf '{"items":[{"title":"Unknown command","subtitle":"Available: toggle on off auto status theme dark light theme-status","valid":false}]}'
  exit 0
fi

items=""
for cmd in $matched; do
  items="$items{\"title\":\"$cmd\",\"subtitle\":\"moonhalo $cmd\",\"arg\":\"$cmd\",\"valid\":true},"
done
items="${items%,}"
printf '{"items":[%s]}' "$items"
```

4. Add **Actions → Run Script**:
   - Language: `/bin/bash`
   - Enable **with input as argv**
   - Script:

```bash
"/path/to/moonhalo" "$1"
```

5. Connect the Script Filter to the Run Script.

Then type `rd280` in Alfred and choose a command such as `toggle` or `theme`.

![Alfred workflow](docs/alfred.png)

## License

MIT. Anyone may use, copy, modify, and distribute this project.
