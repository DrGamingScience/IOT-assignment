# Bài 5. ESP32 gửi dữ liệu qua HTTP

**Phần 2 · Bài tập cá nhân**

- [Project mô phỏng Wokwi](https://wokwi.com/projects/482310331183497217)
- [Kênh ThingSpeak công khai, mã 3606907](https://thingspeak.mathworks.com/channels/3606907)

## Mô hình và mã nguồn

ESP32 đo nhiệt độ và độ ẩm bằng DHT22, đọc chuyển động từ PIR và bật LED theo mức tín hiệu PIR. ESP32 dùng Wi-Fi `Wokwi-GUEST` và ArduinoJson 7 để gửi yêu cầu POST tới `https://api.thingspeak.com/update.json` với `Content-Type: application/json`.

| Thiết bị | Kết nối trên ESP32 | Dữ liệu trên ThingSpeak |
| --- | --- | --- |
| DHT22 | SDA → GPIO15, VCC → 3V3, GND → GND | Field 1 `temperature` (°C), Field 2 `humidity` (%) |
| PIR | OUT → GPIO12, VCC → 3V3, GND → GND | Field 3 `motion` (0 hoặc 1) |
| LED | Anode → GPIO32, cathode qua điện trở 220 Ω → GND | LED báo mức PIR hiện tại |

- [`sketch.ino`](sketch.ino) chứa mã nguồn chính. `loop()` đọc PIR và cập nhật LED ở mỗi vòng. Khi tới hạn gửi, nó chỉ đưa mẫu hợp lệ vào hàng đợi một phần tử với thời gian chờ bằng 0. Tác vụ `postWorker()` xử lý HTTPS riêng và báo kết quả về vòng lặp.
- ESP32 dùng `millis()` để lên lịch gửi 20 giây tính từ lúc bắt đầu lần POST trước. Nếu PIR chuyển từ 0 lên 1, ESP32 ưu tiên gửi ngay khi đủ 15 giây tính từ lúc kết thúc lần POST trước. Cách tính từ lúc kết thúc chừa khoảng an toàn cho độ trễ mạng. Cờ `motionPending` giữ giá trị sự kiện `1` kể cả khi PIR đã trở về `0` trong thời gian chờ.
- Trước khi gửi, chương trình kiểm tra Wi-Fi và gọi `WiFi.reconnect()` nếu mất kết nối. Nếu DHT22 trả về `NaN`, chương trình bỏ qua lần đo và đợi ít nhất 2 giây để đọc lại. HTTP dùng timeout 5 giây cho kết nối và đọc dữ liệu, đặt giới hạn 5 giây cho bắt tay TLS và gọi `http.end()` sau mỗi lần thử.
- `logResponse()` phân biệt lỗi kết nối, mã HTTP 4xx, phản hồi `0` và phản hồi JSON hợp lệ có `channel_id` cùng `entry_id`. Serial chỉ in giá trị cảm biến và thông tin kết quả. Chương trình xác thực chứng chỉ máy chủ bằng DigiCert Global Root G2 và đợi SNTP cung cấp giờ cho việc xác thực TLS.

## Kiểm thử

Kiểm thử trên máy tính chạy trực tiếp logic của sketch với đồng hồ, cảm biến, Wi-Fi và HTTP giả lập. ArduinoJson xử lý dữ liệu JSON thật trong các ca này.

| Ca thử | Kết quả quan sát |
| --- | --- |
| Đến hạn 20 giây | Tạo một yêu cầu định kỳ có `field3=0` và ghi `entry_id` khi nhận HTTP 200 hợp lệ. |
| Có cạnh lên PIR khi yêu cầu trước đang xử lý | LED bật theo PIR. Sự kiện vẫn chờ ở mốc 14.999 giây và được gửi ở mốc 15.000 giây với `field3=1`. |
| Wi-Fi mất kết nối | Không gọi POST. Chương trình gọi reconnect và giữ lại sự kiện PIR đang chờ. |
| DHT22 trả về `NaN` | In `[DHT22]`, bỏ qua POST và chờ 2 giây để đọc lại. |
| Lỗi truyền tải `-11` | In `[TRANSPORT]` và lỗi đọc hết thời gian chờ. |
| HTTP `401` | In `[CLIENT]` và nhắc kiểm tra Write API Key. |
| HTTP `200` với body `0` | In `[REJECTED]` và nhắc kiểm tra khoảng cách gửi. |
| HTTP `200` thiếu mã bản ghi | In `[RESPONSE]`. |

Gửi thử JSON từ máy tính tới API ThingSpeak với khóa mẫu sai nhận HTTP `400` và body `0`. Sketch ưu tiên phân loại theo mã HTTP, nên đây là lỗi `[CLIENT]`. Nhánh `[REJECTED]` được kiểm tra riêng bằng phản hồi giả lập HTTP `200` có body `0`.

Wokwi đã biên dịch sketch cho ESP32 DevKitC v4. Hai link trên mở được khi chưa đăng nhập. Khi DHT22 đọc lỗi với sơ đồ ban đầu, chương trình bỏ qua POST như ảnh bên dưới. Kết quả chạy trực tiếp với sơ đồ đã sửa:

| Ca thử trên Wokwi | Kết quả trên Serial Monitor và ThingSpeak |
| --- | --- |
| Gửi định kỳ với mức mặc định | HTTP `200`, bản ghi `entry_id=1` lúc 23:28:58 với 24 °C, độ ẩm 40% và `motion=0`. |
| Đổi DHT22 sang 39,2 °C và 66%, rồi kích hoạt PIR | LED sáng và Serial báo cạnh lên. Lần đầu gateway Wokwi mất kết nối và Serial in `-1 [TRANSPORT] connection refused`. Sau khi khởi động lại mô phỏng, POST theo sự kiện nhận HTTP `200` và ThingSpeak lưu `entry_id=2` lúc 23:47:44 với `motion=1`. |
| Lặp lại sự kiện PIR để chụp Serial Monitor | POST nhận HTTP `200` với `entry_id=3` lúc 23:50:32. Lần gửi định kỳ kế tiếp lưu `entry_id=4` với `motion=0` lúc 23:51:32. |

Các mốc trên thuộc ngày 02/12/2026 theo UTC+7 và đến từ nhiều phiên mô phỏng. Chu kỳ 20 giây và khoảng chờ 15 giây được kiểm tra theo đồng hồ mô phỏng. Đối chiếu các bản ghi qua [API đọc công khai của kênh](https://api.thingspeak.com/channels/3606907/feeds.json?results=4).

**Serial Monitor trên Wokwi** hiển thị POST theo sự kiện PIR, HTTP `200` và `entry_id=3`.

![Mạch Wokwi và Serial Monitor hiển thị POST PIR thành công](anh/wokwi-serial-pir.png)

**Biểu đồ ThingSpeak** hiển thị hai bản ghi đầu tiên, trong đó nhiệt độ tăng từ 24 lên 39,2 °C, độ ẩm tăng từ 40 lên 66% và chuyển động đổi từ 0 sang 1.

![Biểu đồ nhiệt độ, độ ẩm và chuyển động từ ThingSpeak](anh/thingspeak-bieu-do.png)

[Ảnh Serial Monitor của ca DHT22 đọc lỗi và bỏ qua POST](anh/wokwi-loi-dht22.png).

## Chạy trên Wokwi

1. Mở link project Wokwi ở đầu báo cáo. Project đã có [`sketch.ino`](sketch.ino), [`diagram.json`](diagram.json) và các thư viện trong [`libraries.txt`](libraries.txt).
2. Trong tài khoản ThingSpeak sở hữu kênh, mở **API Keys → Write API Key** để lấy mã của kênh.
3. Bấm **Start Simulation**. Khi chương trình yêu cầu khóa, gõ 16 ký tự vào terminal Serial Monitor rồi nhấn Enter. Wokwi có thể xử lý thao tác dán khác với thao tác gõ. Khóa chỉ lưu trong RAM trong phiên chạy. Chờ dòng `POST ... -> 200` kèm `entry_id`, đổi nhiệt độ và độ ẩm của DHT22, rồi bấm **Simulate Motion** trên PIR.
4. Mở **Public View** của kênh để xem ba biểu đồ. Chụp Serial Monitor sau khi có các lần gửi định kỳ và theo sự kiện. Chụp biểu đồ khi thấy dữ liệu thay đổi. Mở link project Wokwi và link kênh ở cửa sổ ẩn danh để kiểm tra quyền xem.

Tài liệu tham chiếu [ThingSpeak Write Data](https://www.mathworks.com/help/thingspeak/writedata.html), [Wokwi Serial Monitor](https://docs.wokwi.com/guides/serial-monitor) và [Wokwi ESP32 Wi-Fi](https://docs.wokwi.com/guides/esp32-wifi).
