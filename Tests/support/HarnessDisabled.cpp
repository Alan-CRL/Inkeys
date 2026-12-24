// 以关闭测试开关的方式编一份界面呈现夹具入口：基础层测试链接的就是发布版实际执行的拒绝路径。
#undef INKEYS_TESTING
#define INKEYS_TESTING 0
#include "../../Inkeys/Inkeys/Helper/Ui3PresentationFixtureAuth.cpp"
