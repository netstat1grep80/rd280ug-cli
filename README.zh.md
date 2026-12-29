# rd280ug-cli

用命令行控制 BenQ RD280UG 显示器参数。

[English](README.md)

通过 DDC/CI 控制 BenQ RD280UG，可以开关机身背后的 MoonHalo 灯，也可以切换 Coding Dark / Light 色彩模式。

## 为什么写这个软件

官方已经提供了 Display Pilot 2，但每次都要先启动，而且界面功能太多。我日常只需要少数几个操作，所以把最常用的功能提炼出来，做成命令行工具。再配合 Alfred，用起来更方便。

## 使用前

在显示器菜单中打开 DDC/CI：**System → Advanced → DDC/CI → ON**。

## 编译

```bash
make
```

## 用法

```bash
./moonhalo                 # 切换 MoonHalo
./moonhalo toggle
./moonhalo on
./moonhalo off
./moonhalo auto
./moonhalo status

./moonhalo theme           # 切换 Coding Dark / Light
./moonhalo dark
./moonhalo light
./moonhalo theme-status
```

命令成功时会打印当前结果，例如 `on`、`off`、`auto`、`dark`、`light`。

如果当前不是 Dark 或 Light 模式，执行 `theme` 会切到 Dark。

## Alfred

Alfred 工作流需要 Powerpack。请自己创建工作流，不要直接导入别人导出的文件，因为每个人电脑上的 `moonhalo` 路径都不一样。

1. 打开 Alfred Preferences → Workflows，新建一个空白 workflow。
2. 添加 **Inputs → Script Filter**：
   - Keyword：`rd280`
   - 勾选 **with space**
   - Argument：选 **Argument Optional**
   - Language：`/bin/bash`
   - 勾选 **with input as {query}**
3. 贴入下面这段 Script Filter 脚本。把 `/path/to/moonhalo` 换成你编译出来的实际路径：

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
  printf '{"items":[{"title":"未知参数","subtitle":"可用: toggle on off auto status theme dark light theme-status","valid":false}]}'
  exit 0
fi

items=""
for cmd in $matched; do
  items="$items{\"title\":\"$cmd\",\"subtitle\":\"moonhalo $cmd\",\"arg\":\"$cmd\",\"valid\":true},"
done
items="${items%,}"
printf '{"items":[%s]}' "$items"
```

4. 添加 **Actions → Run Script**：
   - Language：`/bin/bash`
   - 勾选 **with input as argv**
   - Script：

```bash
"/path/to/moonhalo" "$1"
```

5. 把 Script Filter 连到 Run Script。

之后在 Alfred 输入 `rd280`，再选择 `toggle`、`theme` 等命令即可。

![Alfred 工作流](docs/alfred.png)

## 协议

MIT。任何人都可以使用、复制、修改和分发本项目。
