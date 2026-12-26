## TPS43 三档指针速度测试 V5

测试分支仅用于直连版右手。Bottom Beta 默认为 5，Stationary Threshold 默认为 10。Studio 保存值优先，升级后请核对这两项。无需清除配对。

键盘运行期间，TPS43 的 Active、Idle-Touch、Idle、LP1、LP2 目标周期依次为 8、12、16、24、32 ms。缩短待机扫描周期会增加待机功耗。测试时先静置 3 分钟，不按键直接短滑，观察第一下是否有响应。

单指移动和长按拖动共用二维滤波。起步阈值为 2 个原始计数，单帧轻微摆动会等待下一帧确认。连续移动使用相同的 XY 平滑系数，停顿超过 60 ms 后重新判定起步。移动速度只影响平滑程度，倍率由键盘层决定。

默认 1×。按住左手 MO1（层 1）为 3×，按住右手 MO2（层 2）为 0.5×。两层同时激活时优先使用 0.5×。松开一个键后按仍激活的层生效，全部松开恢复 1×。只缩放单指移动和长按拖动，双指滚动和按键保持原样。电脑端的指针加速仍会影响实际移动距离。

右手使用 400 kHz I²C，一次读取 9 字节，活动周期目标 8 ms。首次配置通信失败或连续 3 帧通信失败后尝试回退到 100 kHz，重新上电后重试高速。按住左手 MO1 满 3 秒，右手 OLED 显示蓝牙连接参数，松开恢复原画面。

## TPS43 触摸唤醒（trackpad-CD-test 分支）

右手使用 P0.27 控制触控板 LDO。请保持 Backlight 常开且亮度为 100%。自动休眠与手动关机的行为不同。

- **自动休眠**：默认空闲 15 秒后熄屏。右手断开 USB 供电且无操作超过 60 分钟后进入 System OFF，触控板保留供电，LP2 周期从 32 ms 改为 250 ms。手指在触控板上滑动可触发右手唤醒，首次动作可能只用于唤醒。左手若也已休眠，需单独按键唤醒。Studio 中保存的超时设置优先。
- **异常回退**：如果睡前触控板初始化或通信失败，或 RDY 持续为高，右手会切断触控板供电。此时按右手按键唤醒。
- **手动关机**：默认不占用键位。可以在 Studio 将 `&soft_off` 绑定到右手不易误触的位置。两半连接时触发关机，右手会关闭触控板供电。此模式不保留触摸或普通按键唤醒，请确保能分别复位或重新上电再使用。

验证时可临时缩短自动睡眠时间，拔掉 USB，等待蓝牙断开后再滑动触控板。确认右手重新连接、光标和手势恢复，然后恢复原来的超时设置。实际唤醒延迟和电流需在硬件上测量。

## 固件更新与刷写步骤

本版优化了蓝牙连接延迟，依次优先请求 7.5、11.25 和 15 毫秒的连接间隔，实际值由主机决定。按键按下和松开的默认防抖时间均为 **3 毫秒**。按住左手 MO1 满 3 秒，可在右手主控屏幕查看实际连接间隔和 P 值，松开即恢复原画面。

**升级前请先备份自定义键位和设置。** 重置会清除已保存的设置和蓝牙配对。为使新版默认值生效，请使用同一型号、同一分支固件包，按以下顺序操作。

1. 先将同一个 `settings_reset` 固件分别刷入左手和右手，等两边完成重置。
2. 再将文件名含 `left` 的固件刷入左手，含 `right` 的固件刷入右手。
3. 重启两半，在电脑或手机上移除旧配对，重新配对。恢复自定义设置时，请保留 3 毫秒防抖值。

本版已支持通过蓝牙在 **DYA Studio** 中改键。蓝牙传输较慢，读取配置和保存改动都可能需要较长时间。请等待操作完成后再断开连接。**建议优先用 USB 数据线连接右手主控进行改键。**

## Firmware update and flashing instructions

To reduce Bluetooth latency, the keyboard requests a 7.5 ms connection interval first, then 11.25 ms and 15 ms if needed. The host determines the actual interval. Both press and release debounce default to **3 ms**. Hold MO1 on the left half for 3 seconds to see the negotiated interval and peripheral latency (P) on the right display. Release MO1 to return to the normal screen.

**Back up your custom keymap and settings first.** Resetting clears saved settings and Bluetooth pairings. To apply the new defaults, use one firmware package for your model and branch and follow these steps in order.

1. Flash the same `settings_reset` firmware to each half. Wait for both resets to finish.
2. Flash the file containing `left` to the left half and the file containing `right` to the right half.
3. Restart both halves, forget the old pairing on your computer or phone, and pair again. Keep debounce at 3 ms when restoring custom settings.

You can now remap keys over Bluetooth in **DYA Studio**. Bluetooth transfers are slower, so loading and saving settings can take longer. Wait for each operation to finish before disconnecting. **For faster editing, connect the right half via a USB data cable.**

---

## DYA Studio 蓝牙改键

1. 将键盘与电脑配对，选择蓝牙输出，再打开 [DYA Studio](https://studio.dya.cormoran.works/) 选择 Bluetooth。USB 和蓝牙均无需解锁。
2. 右手主控切换到蓝牙输出时会广播 60 秒。如搜索不到键盘，按住左手 L1，再按 **C** 重新广播 60 秒。广播结束后仍可继续当前连接。此键位替代了 L1 上原先透传的 C。
3. 蓝牙改键时，固件会拒绝 Studio 的通道切换请求，网页可能显示切换失败。如需通过页面切换，请先使用 USB 输出并通过 USB 连接 Studio。实体切换键仍可使用，切换前请保存改动。

请仅连接可信设备。60 秒只限制广播时间，不会锁定改键权限。

## DYA Studio over Bluetooth

1. Pair the keyboard, select Bluetooth output and choose Bluetooth in [DYA Studio](https://studio.dya.cormoran.works/). Neither USB nor BLE requires an unlock key.
2. The right central advertises for 60 seconds when BLE becomes the active output. To advertise again, hold left L1 and tap **C**. This replaces the transparent C binding on L1. An existing session can continue after the window ends.
3. Firmware rejects Studio profile changes over BLE. The page may show a failed switch. Select USB output and connect Studio over USB to switch profiles from the page. Hardware profile keys still work. Save before switching.

Use trusted hosts only. The timer controls discovery and does not lock the editor.

---

# 防抖时间调整 / Debounce Adjustment

**更新时间 / Last updated：2026/12/22**

## 中文说明

防抖默认值为 **3 ms**，可在 **1–20 ms** 范围内调整。**数值越小，按键响应延迟越低，但对键盘轴体的机械性能要求越高**：如果轴体回弹或触点不稳定，过小的防抖值容易出现双击、连击或断触，需要适当调大；如果轴体品质较好，可以尝试 1–3 ms。修改后会掉电保存，并自动同步到左右两半。

### 按键调整（L2 层）

- 按住层 2 切换键 `&mo 2`；
- 在 L2 层，`END` 键左侧相邻的两个按键依次为：靠左的按键是 `Debounce -`（每按一次减 1 ms），紧邻 `END` 左侧的按键是 `Debounce +`（每按一次加 1 ms）；
- 到达 1 ms 或 20 ms 后不再变化。DYA Studio 键位编辑器的“其他/Misc”分类中也能看到 `Debounce -` 和 `Debounce +`。

### 通过 DYA Studio 调整

1. 刷入包含本功能的固件并连接键盘（USB 或蓝牙）。
2. 打开 DYA Studio，进入左侧 **Settings** 页面。
3. 在 Power Management 下方点击展开 **Advanced Settings**。
4. 点击 `debounce` 分组展开，修改 `ms` 的数值（1–20）；输入后先写入运行内存。
5. 点击 `debounce` 分组右上角的 **Save** 保存到键盘 flash；**Discard** 撤销未保存修改，**Reset** 恢复默认 3 ms。
6. 如果列表为空，点击 Advanced Settings 右上角的 **Reload**；如果仍看不到 `debounce`，请确认已刷入最新固件（固件需注册 `debounce` 自定义子系统）。

> `debounce` 分组中可以切换 Central / Peripheral 来源；修改 Central 或使用按键会自动同步到另一侧，单独修改 Peripheral 只影响副手半边。

## English

The default debounce value is **3 ms** and can be adjusted from **1 to 20 ms**. **A smaller value lowers key response latency, but places higher demands on the mechanical performance of the switches**: noisy or slow switches may chatter, double-type or miss presses at very low values, in which case the debounce time should be increased; with good switches you can try 1–3 ms. The value is persisted across reboots and synced to both halves.

### With keys (layer 2)

- Hold layer 2 with `&mo 2`.
- On layer 2, the two keys immediately to the left of `END` are, from left to right: `Debounce -` (1 ms down per press) and `Debounce +` (1 ms up per press, next to `END`).
- Values clamp at 1 ms and 20 ms. `Debounce -` and `Debounce +` also appear under the Misc category in DYA Studio's keymap editor.

### With DYA Studio

1. Flash the firmware with this feature and connect the keyboard over USB or Bluetooth.
2. Open DYA Studio and go to the **Settings** tab.
3. Expand **Advanced Settings** below Power Management.
4. Expand the `debounce` section and edit `ms` (1–20). The value is written to RAM first.
5. Click **Save** in the `debounce` section to persist it to flash; **Discard** reverts unsaved edits and **Reset** restores the default 3 ms.
6. If the list is empty, click **Reload** in Advanced Settings. If `debounce` is still missing, make sure the latest firmware with the registered `debounce` custom subsystem is flashed.

> The `debounce` section has Central / Peripheral sources. Editing Central or using the keys syncs to the other half automatically; editing only Peripheral changes the peripheral half alone.

DYA Studio 使用网址 / DYA Studio: https://studio.dya.cormoran.works/

---
2026/5/21 重大更新 offset适配了dya-studio 比ZMK-studio好用一些。可以下载当前版本的新固件，以便支持dya-studio.另附dya-studio的下载链接(https://github.com/tokyo2006/dya-studio/actions/runs/25962140568)     目前有windows 和macos两个版本。
          Update: The offset is compatible with dya-studio and works slightly better than ZMK-studio. You can download the latest firmware to support dya-studio.The download link for dya-studio is https://github.com/tokyo2006/dya-studio/actions/runs/25962140568.  Two versions available: Windows and MacOS.
          The website of dya studio:https://studio.dya.cormoran.works/
## Offsetkey 键位图

![Diagram of config/eyelash_corne.keymap](keymap-drawer/offsetkey.svg "generated by @caksoylar's Keymap Drawer")
