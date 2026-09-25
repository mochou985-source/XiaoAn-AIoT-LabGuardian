# 第三方依赖

本仓库保留运行所需组件及各组件原有 LICENSE/NOTICE。项目自身代码的使用范围遵循仓库已有授权说明；未标明许可的代码不推定可任意再许可。

- ESP-IDF：构建基线 v5.5.4，由 Espressif 官方工具链安装。
- ESP-DL：components/esp-dl，3.2.4，对应官方提交 7089b94a76206825bddba57a6385d46cc08c0a6b 的 esp-dl 包；CMake 显式声明 esp-dsp 依赖，使离线组件构建也能解析头文件。
- ESP-WHO：components/esp-who，基于 2475f1456e49492d71e2e20e499377a8fd747ae4，保留 who_frame_cap_node.cpp、who_cam/CMakeLists.txt、who_cam/idf_component.yml、who_cam_define.hpp、who_p4_cam.cpp、who_task_state.cpp 的当前本地适配。
- human_face_detect / human_face_recognition：随附 Espressif 模型和组件，不含个人登记的人脸数据库。
- esp_h264 / esp-dl 中的预编译加速库：保留上游分发文件及原许可，属于构建依赖，不是本项目烧录产物。
- GT911 触摸驱动：保留读数失败上报修复，并在 CMake 显式声明 esp_lcd_touch 依赖。
- 其他 ESP 组件由各目录 idf_component.yml、LICENSE 记录，下载组件的精确版本固定在 main/idf_component.yml；含本机绝对路径的 dependencies.lock 自动生成且不上传。managed_components 由组件管理器获取。
- Web 依赖由各自 package-lock.json 锁定；Python 平台依赖见 gateway/requirements.txt。

第三方示例和无关模型演示未作为项目功能宣传；保留必要源码、头文件、模型与许可。
