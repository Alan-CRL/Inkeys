#!/usr/bin/env python
"""Inkeys 测试统一入口。用法见 python Tests/run.py --help。"""
import argparse
import os
import sys

sys.dont_write_bytecode = True  # 不在源码目录旁生成 __pycache__
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from runner import main  # noqa: E402

HELP = """示例:
  python Tests/run.py                       只构建并运行受当前改动影响的用例
  python Tests/run.py --all                 全量（基准与需要抢前台的除外）
  python Tests/run.py bar layout            同时匹配 bar 和 layout 的用例
  python Tests/run.py ui3/wake-signal       单个用例
  python Tests/run.py --new bar/我的用例    新建一个可直接编译的测试文件
  python Tests/run.py [warp] ~setting       带 warp 标签且不含 setting
  python Tests/run.py --list bar            只列出，不运行
退出码: 0 全部通过；1 有失败、崩溃、超时或不稳定；2 构建或用法错误；3 没有失败，但有选中的用例没能运行。"""


def parse():
    parser = argparse.ArgumentParser(description="Inkeys 测试运行器", epilog=HELP, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("words", nargs="*", help="名字、标签或完整编号；多个词同时满足，逗号表示任选，~ 表示排除")
    parser.add_argument("--all", action="store_true", help="运行全部用例")
    parser.add_argument("--list", action="store_true", help="只列出用例")
    parser.add_argument("--bench", action="store_true", help="包含性能基准")
    parser.add_argument("--config", default=None, help="构建配置，默认 Test")
    parser.add_argument("--platform", default=None, help="目标平台，默认本机架构")
    parser.add_argument("--asan", action="store_true", help="用 AddressSanitizer 构建并运行，查越界、释放后使用等内存错误（单独的产物，首次较慢）")
    parser.add_argument("--coverage", action="store_true", help="收集代码覆盖率，列出覆盖最低的产品源文件")
    parser.add_argument("--since", metavar="提交", help="受影响分析的比较基准，默认取未提交的改动")
    parser.add_argument("--new", metavar="领域/名字", help="新建一个测试文件")
    parser.add_argument("--product", action="store_true", help="同时构建可直接运行的 Inkeys.exe")
    parser.add_argument("--build-only", action="store_true", help="只构建，不运行")
    parser.add_argument("--no-build", action="store_true", help="不检查新旧也不构建，直接用现有程序")
    parser.add_argument("--jobs", type=int, default=0, help="本次最多同时运行几项（不会超过全机上限）")
    parser.add_argument("--repeat", type=int, default=1, help="每个用例运行几次")
    parser.add_argument("--timeout", type=float, default=0, help="单个用例的超时秒数")
    parser.add_argument("--no-retry", action="store_true", help="失败后不复跑")
    parser.add_argument("--keep", action="store_true", help="通过的用例也保留输出与产物")
    parser.add_argument("--wait-env", type=float, default=0, metavar="分钟", help="环境不满足时最多等多久再补跑")
    parser.add_argument("--request", metavar="用例", help="申请运行需要抢前台的用例")
    parser.add_argument("--approve", metavar="用例", help="记录用户的同意（all 表示全部前台用例）；必须写 --note")
    parser.add_argument("--deny", metavar="用例", help="记录用户的拒绝")
    parser.add_argument("--hours", type=float, default=0, help="同意的有效时长；不写则只对一次运行有效")
    parser.add_argument("--note", default="", help="申请理由，或用户同意的原话")
    parser.add_argument("--initiator", default="", help=argparse.SUPPRESS)
    parser.add_argument("--baselines", action="store_true", help="列出等待核对的画面")
    parser.add_argument("--ask-baseline", metavar="画面", help="拿不准时请用户看，看板“审批”会出现未读标识；须写 --note 说明哪里拿不准")
    parser.add_argument("--accept-baseline", metavar="画面", help="采用新画面：编号、画面名、以 * 结尾的前缀，逗号分隔；minor 表示全部次要画面，all 表示全部。须先逐张看图，并写 --note")
    parser.add_argument("--clean", nargs="?", const="", default=None, metavar="任务", help="把任务的运行产物移到回收站；不写任务名时取当前任务，all 表示全部")
    parser.add_argument("--clean-legacy", action="store_true", help="列出以往散落的测试产物；加 --confirm 才移动")
    parser.add_argument("--confirm", action="store_true", help="用户已确认清单，执行移动")
    parser.add_argument("--dry-run", action="store_true", help="只列出将要清理的内容")
    parser.add_argument("--failed", action="store_true", help="只重跑最近一次没有通过的用例")
    parser.add_argument("--self-test", action="store_true", help="检查运行器自身的判定、批准、选择与清理规则；改过 Tests/runner 后运行")
    parser.add_argument("--board", action="store_true", help="启动看板（已在运行则直接复用）并打印地址；测试开始前先把地址发给用户")
    parser.add_argument("--serve", action="store_true", help="启动本地看板（平时由首次运行自动启动）")
    return parser.parse_args()


if __name__ == "__main__":
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="replace", line_buffering=True)
    try:
        code = main.run(parse())
    except OSError:
        # 输出接到 head 之类提前退出的命令时，写标准输出会失败；这时不必再打印一长串异常。
        try:
            sys.stdout.flush()
        except OSError:
            os._exit(2)
        raise
    sys.exit(code)
