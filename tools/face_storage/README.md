# 人脸摄像头与存储恢复

本机 WhoP4Cam + ESP-WHO 检测使用原单相机拥有者及 PPA 90°逆时针路径。
SPIFFS 挂载失败不再阻断摄像头初始化。数据库不可用时仍显示真实画面和人脸框，身份验证、注册、列表、删除返回失败并报告 `FACE_STORAGE_UNAVAILABLE`。

首次初始化仅允许满足全部条件的分区：类型 DATA、子类型 SPIFFS、标签严格为 `storage`，未加密且可写；初次不格式化挂载失败，随后完整逐字节读取该分区且每字节均为 `0xFF`。
只有此分支才再次注册并启用 `format_if_mount_failed`；任何非空字节、读取失败、错误标签或缺失分区均不格式化。`model`、NVS、应用分区不扫描或修改。
已有非空损坏分区保留，需另行备份检查，不做自动擦除。数据库和名字文件不一致时也降级检测，避免把残留特征误当作有效身份。

持久化注册仅在特征保存及名字文件完整写入成功后报告成功。名字文件先写 `.tmp`，提交前把当前 `.txt` 保存为 `.bak`；失败停用身份命令，保留可恢复文件。底层 ESP-DL 特征文件与名字文件仍不是跨文件事务，意外掉电后的不一致会在下次启动检测并停止身份操作，不会假称保存成功。

兼容 `face_mode_start` 改为复用同一产品人脸流水线，调用者先初始化UI；无独立格式化、第二路摄像头或另一套旋转。

API：`bool face_recognizer_storage_ready(void)`、`esp_err_t face_recognizer_storage_error(void)`；原事件枚举数值保留，新事件追加在末尾。

验证：三个源文件使用实际工程 ESP-IDF 参数通过语法检查；空白判定10项主机回归覆盖首/中/末非FF、各块读取失败、完整末字节、空参数和1字节分区。没有上板、烧录或擦除操作。

官方流程依据：本机ESP-IDF v5.5.4 `components/spiffs/esp_spiffs.c` 失败时释放挂载上下文，允许再次注册；[官方SPIFFS文档](https://docs.espressif.com/projects/esp-idf/en/v5.2/esp32/api-reference/storage/spiffs.html)说明`format_if_mount_failed`行为。
