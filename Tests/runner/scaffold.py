"""新建测试文件：写好就能编译、列出和运行，工程里的文件列表自动对齐。"""
import os
import re

from . import projects

TEMPLATE = """#include "../support/Fixture.h"

// 需要的产品模块直接导入，例如：import Inkeys.UI.Bar.Metrics;

using namespace Inkeys::Testing;

// 标签：先写一个层级（pure 纯计算、warp 离屏渲染、gpu 真实显卡、window 隐藏桌面窗口、
// present 需要真实呈现、desktop 必须抢前台），再写领域与主题。
TEST_CASE("{title}", "[pure][{area}]")
{{
	SECTION("把这里换成要验证的行为")
	{{
		CHECK(1 + 1 == 2);
	}}
}}
"""


def create(root, name, areas):
    area, _, title = name.partition("/")
    if area not in areas or not title.strip():
        print("写成「领域/名字」。现有领域：" + "、".join(areas))
        return 2
    stem = re.sub(r'[\\/:*?"<>|\s]+', "_", title.strip())
    path = os.path.join(root, "Tests", area, stem + ".test.cpp")
    if os.path.exists(path):
        print("文件已存在：" + os.path.relpath(path, root))
        return 2
    # 仓库约定：C++ 源文件用 UTF-8 BOM 与 CRLF。
    with open(path, "w", encoding="utf-8-sig", newline="\r\n") as stream:
        stream.write(TEMPLATE.format(title=title.strip().replace('"', "'"), area=area))
    projects.sync(root)
    print("已创建 %s\n运行：python Tests/run.py \"%s/%s\"" % (os.path.relpath(path, root), area, title.strip()))
    return 0
