# BÁO CÁO PHƯƠNG PHÁP VÀ PHÂN TÍCH LÝ LUẬN: HỆ THỐNG CHẤM CÔNG NHẬN DIỆN KHUÔN MẶT TINYML TRÊN VI ĐIỀU KHIỂN ESP32-S3

**Phiên bản hệ thống:** `face_s3_v0.2.0-Full` (so sánh đối chứng với `v0.1.0` và 4 biến thể Ablation)  
**Ngày lập:** 22/12/2026  
**Trạng thái xác minh:** Đã hoàn tất huấn luyện, nén mô hình, kiểm chứng chống rò rỉ dữ liệu, mô phỏng INT8 trên server và kiểm thử đơn vị C++17; **chưa biên dịch bằng `idf.py` và chưa đo thời gian/RAM thực tế trên board ESP32-S3**.

---

## 1. Đặt vấn đề và Ràng buộc Phần cứng TinyML

### 1.1. Bài toán chấm công nhận diện khuôn mặt biên (On-Device Open-Set Identification)
Hệ thống chấm công khuôn mặt cục bộ trên vi điều khiển (MCU) yêu cầu toàn bộ quy trình — từ thu ảnh camera, phát hiện khuôn mặt, căn chỉnh hình học, trích xuất vector đặc trưng (embedding), so khớp 1:N đến quyết định danh tính hoặc từ chối người lạ (`UNKNOWN`) — đều phải thực thi hoàn toàn ngoại tuyến (**offline**) trên chip **ESP32-S3**, không gửi ảnh khuôn mặt lên máy chủ.

Về mặt học máy, đây là bài toán **nhận diện tập mở (Open-Set 1:N Face Identification)**, khắt khe hơn bài toán phân loại ảnh tập đóng (Closed-Set Classification) ở hai điểm cốt lõi:
1. **Không gian đặc trưng phải bảo toàn khoảng cách góc (metric learning):** Mạng không dự đoán xác suất lớp cố định, mà ánh xạ khuôn mặt vào mặt cầu đơn vị $\mathbb{S}^{d-1}$ sao cho hai ảnh cùng người có góc nhỏ và hai người khác nhau (kể cả chưa từng gặp lúc huấn luyện) có góc lớn.
2. **Đánh đổi bất đối xứng giữa TIR và FPIR:** Nhận nhầm người lạ thành nhân viên (False Positive Identification Rate — **FPIR**, mục tiêu $\le 1\%$) gây rủi ro chấm công sai nghiêm trọng hơn từ chối nhầm, đòi hỏi biên tách lớp (*separation margin*) giữa phân bố người đúng và người lạ phải đủ rộng sau khi nén mô hình.

### 1.2. Ràng buộc kiến trúc ESP32-S3 và 3 nút thắt tài nguyên độc lập
ESP32-S3 sử dụng lõi kép Xtensa LX7 (240 MHz) tích hợp **bộ mở rộng lệnh vector PIE (Processor Instruction Extensions)** hỗ trợ tính toán SIMD 128-bit cho số nguyên **INT8** (tính song song 16 phép nhân-cộng 8-bit mỗi chu kỳ), đi kèm 512 KB SRAM nội, Flash ngoài (thường 8–16 MB) và PSRAM ngoài (thường 8 MB Octal).

Từ kiến trúc phần cứng này, ta rút ra hai hệ quả thiết kế quan trọng:
- **Không thể triển khai trên ESP32 DevKit thường (Xtensa LX6):** Chip ESP32 đời cũ không có tập lệnh PIE cho INT8 SIMD và bản phổ thông không có PSRAM (chỉ 520 KB SRAM), không đủ chứa đồng thời buffer camera (~150–225 KB) và đỉnh tensor kích hoạt của mạng trích đặc trưng (~300–784 KB).
- **Tối ưu TinyML phải giải quyết đồng thời 3 nút thắt độc lập:**
  1. **Dung lượng Flash (trọng số):** Quyết định kích thước phân vùng firmware và băng thông đọc trọng số từ Flash/PSRAM.
  2. **Số phép nhân-cộng (MACs):** Quyết định trực tiếp độ trễ suy luận (mục tiêu toàn lượt $p_{95} \le 500\text{ ms}$).
  3. **Đỉnh bộ nhớ kích hoạt (Peak Activation RAM) & bộ nhớ Gallery:** Quyết định khả năng chạy ổn định không tràn bộ nhớ khi bật camera.

Nếu chỉ thực hiện **giảm bit (PTQ INT8)**, dung lượng Flash giảm $4\times$, nhưng **số tham số, số MACs và cấu trúc đồ thị vẫn giữ nguyên** (`3,40M` tham số, `440,4M` MACs). Do đó, cần kết hợp thêm các kỹ thuật nén kiến trúc, phân rã ma trận, cắt tỉa có cấu trúc, chưng cất tri thức và tối ưu cấp hệ thống.

---

## 2. Cơ sở Lý thuyết và Khảo sát Nghiên cứu Liên quan

Tổng quan các công trình tiêu biểu về nhận diện khuôn mặt siêu nhẹ cho thiết bị biên và MCU cho thấy 4 hướng tiếp cận chính:

| Công trình / Dòng nghiên cứu | Ý tưởng cốt lõi | Hạn chế khi áp dụng vào dự án dữ liệu nhỏ |
|---|---|---|
| **MobileFaceNet** (Chen et al., 2018) | Dùng *Inverted Residual* (Depthwise Separable Conv) + *Global Depthwise Conv (GDC)* thay Global Average Pooling để giữ trọng số không gian của mắt/mũi/miệng. | Cần tập huấn luyện hàng trăm nghìn đến hàng triệu ảnh (MS1M / WebFace600K) để hội tụ trên không gian góc. |
| **PocketNet** (Boutros et al., CVPRW 2022) & **GhostFaceNets** (Alansari et al., 2023) | Dùng NAS hoặc Ghost Module kết hợp Multi-step Knowledge Distillation để thu gọn mạng xuống ~0,9M tham số. | Vẫn yêu cầu huấn luyện lại từ đầu trên tập dữ liệu quy mô triệu ảnh để đạt độ chính xác $>98\%$. |
| **EdgeFace** (George et al., IEEE TBIOM 2024) | Ứng dụng **Low-Rank Linear Transformations** (phân rã ma trận bậc thấp) vào các tầng dày để cắt mạnh tham số mà giữ nguyên độ chính xác. | Phù hợp cao để nén các tầng Fully Connected chiếm tỷ trọng lớn trong Flash. |
| **Network Slimming** (Liu et al., ICCV 2017) | **Structured Channel Pruning** — cắt bỏ hẳn các kênh dư thừa theo độ lớn hệ số co giãn BatchNorm $|\gamma|$, tạo đồ thị gọn thật. | Cần bước fine-tune phục hồi sau khi cắt để tránh tụt độ chính xác. |
| **QuantFace / Ef-QuantFace** (Boutros et al., ICPR 2022–2023) | Nén và lượng tử hóa **trực tiếp trên mô hình Pretrained** kết hợp **Self-Distillation trên tập dữ liệu rất nhỏ** (vài nghìn ảnh hoặc ảnh tổng hợp). | Giải quyết trực tiếp bài toán không có tập triệu ảnh trong phòng thí nghiệm nhưng vẫn muốn nén sâu và giữ độ chính xác cao. |

### Luận điểm phương pháp luận cốt lõi
Từ tổng quan trên, nhóm đề xuất **chiến lược thực nghiệm hai nhánh có kiểm soát**:
1. **Nhánh 1 (Ablation Study — Train từ đầu trên tập nhỏ 8,8k ảnh):** Kiểm chứng định lượng đóng góp riêng lẻ của từng kỹ thuật (*Architecture Co-Design $0.5\times/128\text{d}$*, *Knowledge Distillation*, *QAT*, *Structured Pruning*) và **chứng minh thực nghiệm nút thắt dữ liệu** khi huấn luyện từ trọng số ngẫu nhiên.
2. **Nhánh 2 (Giải pháp chốt `v0.2.0-Full` — Nén trực tiếp trên Pretrained):** Tổng hợp ý tưởng của **EdgeFace** (Low-Rank SVD trên tầng `fc.weight`) + **Network Slimming** (Structured Channel Pruning 30% trên các khối Conv) + **Ef-QuantFace** (Self-Distillation Recovery + QAT trên 8,8k ảnh) + **ESP-PPQ INT8** + **System-Level Optimization** để đạt đồng thời hai mục tiêu: **nhẹ hơn ~50% Flash / ~30% MACs** và **giữ độ chính xác chấm công $\approx 99,6\%$**.

---

## 3. Đường ống Toán học Đầu-Cuối (End-to-End Formulation)

```mermaid
flowchart LR
    CAM["Camera OV2640\nQVGA 320x240 RGB565"] --> DET["Phát hiện mặt & 5 điểm\nMSR+MNP (S3) / SCRFD (Server)"]
    DET --> QG["Early-Exit Quality Gate\nKích thước, Yaw, Sáng, Độ nét"]
    QG -- "Đạt chất lượng" --> ALIGN["Căn chỉnh Umeyama 2D\n112x112 RGB -> INT8 (exp=-7)"]
    QG -- "Mờ / Tối / Nghiêng" --> SKIP["Bỏ qua khung hình\n(Tiết kiệm CPU)"]
    ALIGN --> MFN["face.espdl (v0.2.0-Full)\nSVD r=128 + Pruned 30% + INT8"]
    MFN --> DEQ["Giải lượng tử (exp=-5)\n& Chuẩn hóa L2"]
    DEQ --> MATCH["So khớp Cosine 1:N\nFloat32 / INT8 Gallery\nNgưỡng = 0.3830"]
    MATCH --> OUT["ID nhân viên hoặc\n'Khong co trong danh sach'"]
```

### 3.1. Căn chỉnh hình học 5 điểm (Umeyama 2D Similarity Transform)
Mạng nhận diện khuôn mặt rất nhạy với dịch chuyển, xoay và tỷ lệ. Từ 5 điểm mốc trên ảnh gốc $S = \{(\mathbf{s}_i)\}_{i=1}^5$ theo thứ tự cố định (`left_eye`, `right_eye`, `nose`, `left_mouth`, `right_mouth`, gốc trên-trái theo góc nhìn người xem) và 5 điểm đích chuẩn ArcFace $D = \{(\mathbf{d}_i)\}_{i=1}^5$ trên khung $112 \times 112$, ta tìm phép biến đổi đồng dạng 2D (4 bậc tự do: tỷ lệ đồng nhất, xoay, tịnh tiến, không lật ảnh):

$$M = \begin{bmatrix} a & -b & t_x \\ b & a & t_y \end{bmatrix}$$

Thay vì dùng thuật toán SVD tổng quát vốn tốn bộ nhớ và thư viện trên MCU, nghiệm tối ưu bình phương tối thiểu dạng đóng (Umeyama 2D) được tính trực tiếp chỉ bằng vài chục phép cộng/nhân:

$$\bar{\mathbf{s}} = \frac{1}{5}\sum_{i=1}^5 \mathbf{s}_i, \quad \bar{\mathbf{d}} = \frac{1}{5}\sum_{i=1}^5 \mathbf{d}_i, \quad \tilde{\mathbf{s}}_i = \mathbf{s}_i - \bar{\mathbf{s}}, \quad \tilde{\mathbf{d}}_i = \mathbf{d}_i - \bar{\mathbf{d}}$$

$$a = \frac{\sum_{i=1}^5 (\tilde{s}_{ix}\tilde{d}_{ix} + \tilde{s}_{iy}\tilde{d}_{iy})}{\sum_{i=1}^5 (\tilde{s}_{ix}^2 + \tilde{s}_{iy}^2)}, \qquad b = \frac{\sum_{i=1}^5 (\tilde{s}_{ix}\tilde{d}_{iy} - \tilde{s}_{iy}\tilde{d}_{ix})}{\sum_{i=1}^5 (\tilde{s}_{ix}^2 + \tilde{s}_{iy}^2)}$$

$$t_x = \bar{d}_x - (a\bar{s}_x - b\bar{s}_y), \qquad t_y = \bar{d}_y - (b\bar{s}_x + a\bar{s}_y)$$

Phép biến đổi nghịch đảo $M^{-1}$ ánh xạ từng tọa độ đích $(d_x, d_y)$ về ảnh gốc và nội suy song tuyến tính (bilinear) với viền `constant 0`, đảm bảo mã C++ trên ESP32-S3 (`main/face_align.hpp`) khớp toán học với bản tham chiếu Python (`src/align.py`).

### 3.2. Lượng tử hóa đối xứng lũy thừa cơ số 2 cho ESP32-S3 (`w8a8`)
Khác với lượng tử hóa affine bất đối xứng ($q = \text{round}(x/s) + z$), phần cứng ESP-DL trên ESP32-S3 sử dụng **lượng tử hóa đối xứng với thang chia lũy thừa cơ số 2** ($s = 2^e$, $z = 0$) để thay phép nhân số thực bằng phép dịch bit (bit-shift) cực nhanh:

- **Đầu vào (`input.1`, layout `NHWC [1, 112, 112, 3]`, `exp = -7`):**
  $$x_{\text{float}} = \frac{p_{\text{RGB}} - 127.5}{127.5} \in [-1, 1], \qquad q_{\text{in}} = \text{clip}\!\left(\text{round}\!\left(\frac{x_{\text{float}}}{2^{-7}}\right), -128, 127\right)$$
- **Đầu ra (`embedding`, shape `[1, 512]`, `exp = -5`):**
  $$\mathbf{z}_{\text{float}} = \mathbf{q}_{\text{out}} \cdot 2^{-5} = 0.03125 \cdot \mathbf{q}_{\text{out}}$$

**Gộp đồ thị tương đương `Linear + BatchNorm1d`:** ESP-PPQ chuyển đổi nút `BatchNormalization` độc lập thành `Conv2d 1×1`, gây lỗi trên đầu ra 2 chiều `[1, D]` sau tầng `Linear`. Ta gộp chính xác về mặt toán học:

$$W_{\text{fold}} = W \odot \left(\frac{\gamma}{\sqrt{\sigma^2 + \epsilon}}\right), \qquad b_{\text{fold}} = \beta + (b - \mu) \odot \left(\frac{\gamma}{\sqrt{\sigma^2 + \epsilon}}\right)$$

Phép gộp này vừa loại bỏ hẳn 1 tầng khi suy luận trên MCU, vừa đạt sai số số học FP32 bằng $0.00 \times 10^0$ trên kiểm thử ONNX Runtime.

### 3.3. Quy tắc đăng ký, so khớp 1:N và thước đo đánh giá
- **Đăng ký (Enrollment):** Với $K \in [3, 5]$ ảnh của người $u$, chuẩn hóa từng vector $\hat{\mathbf{z}}_k = \mathbf{z}_k / \|\mathbf{z}_k\|_2$ (loại vector `NaN/Inf` hoặc chuẩn $\le 10^{-12}$), tạo mẫu đại diện bằng tâm cầu:
  $$\mathbf{t}_u = \frac{\frac{1}{K}\sum_{k=1}^K \hat{\mathbf{z}}_k}{\left\|\frac{1}{K}\sum_{k=1}^K \hat{\mathbf{z}}_k\right\|_2}$$
- **So khớp và từ chối mở:** Với truy vấn $\hat{\mathbf{q}}$, tính $s_u = \hat{\mathbf{q}}^\top \mathbf{t}_u$, tìm điểm cao nhất $s_{(1)}$ và cao nhì $s_{(2)}$. Trả về `UNKNOWN` nếu: (i) danh sách rỗng, (ii) $s_{(1)} < \tau$, hoặc (iii) đồng hạng $|s_{(1)} - s_{(2)}| \le 10^{-7}$.
- **Chỉ số đánh giá:**
  - $\text{TIR} = \frac{\text{Số lượt người đăng ký trả đúng ID}}{\text{Tổng lượt người đăng ký}}$ (từ chối và nhầm ID đều tính là sai).
  - $\text{FPIR} = \frac{\text{Số lượt người lạ bị gán bất kỳ ID nào}}{\text{Tổng lượt người lạ}}$.
  - **Biên tách lớp (Separation Margin):** $\Delta_{\text{margin}} = Q_{0.05}(s_{\text{genuine}}) - \max(s_{\text{impostor}})$ — đo độ rộng khoảng an toàn thực sự trong không gian embedding.

---

## 4. Phân tích Lý luận 5 Trụ cột Tối ưu TinyML Ngoài Giảm Bit

### 4.1. Phân rã bậc thấp Low-Rank SVD trên tầng `fc.weight` (Đánh vào nút thắt Flash)
Phân tích phân bố trọng số của `w600k_mbf.onnx` (`3.400.448` tham số, `440,4M` MACs) phát hiện một sự mất cân đối cực lớn:
- Riêng **1 ma trận cuối `fc.weight`** kích thước $512 \times 3136$ chiếm tới **1.605.632 tham số (47,2% toàn bộ mô hình $\approx 1,6\text{ MB}$ Flash)**, nhưng chỉ tiêu tốn **1,61M MACs (0,36% tổng phép tính)**.

Áp dụng phân rã giá trị kỳ dị (SVD) rút gọn bậc $r$:

$$W_{512 \times 3136} = U \Sigma V^\top \approx \underbrace{(U_r \Sigma_r^{1/2})}_{A \in \mathbb{R}^{512 \times r}} \cdot \underbrace{(\Sigma_r^{1/2} V_r^\top)}_{B \in \mathbb{R}^{r \times 3136}}$$

Thay 1 tầng `Gemm(3136 → 512)` bằng 2 tầng `Gemm(3136 → r)` + `Gemm(r → 512)`:
- Số tham số giảm từ $512 \times 3136 = 1.605.632$ xuống $r(3136 + 512) = 3648r$.
- Với $r = 128$: tầng FC chỉ còn `466.944` tham số (**giảm 70,9% tầng FC**, tiết kiệm ngay **1.138.688 tham số $\approx 1,1\text{ MB}$ Flash**).
- *Lý luận về năng lượng phổ:* Vì `fc.weight` được huấn luyện bằng ArcFace (các hàng gần trực giao trong không gian 512 chiều), năng lượng ma trận giữ lại tại $r=128$ là $53,38\%$. Điều này giải thích vì sao cắt SVD thuần không đủ mà cần đi kèm **Self-Distillation Recovery** để chiếu lại không gian con khuôn mặt thực tế vào hạng $r=128$.

### 4.2. Cắt tỉa kênh có cấu trúc — Structured Channel Pruning (Đánh vào nút thắt MACs)
Để giảm tốc độ suy luận thực tế trên ESP32-S3, cần tác động vào **49 lớp `Conv` chiếm 99,64% tổng MACs (`438,8M`)**:
- **Tại sao bắt buộc dùng Structured Pruning thay vì Unstructured Pruning?** Cắt tỉa phi cấu trúc chỉ đặt trọng số về 0 trong ma trận dày; phần cứng ESP32-S3 không có bộ tăng tốc ma trận thưa nên độ trễ và RAM không giảm. Cắt tỉa có cấu trúc xóa vật lý toàn bộ kênh thừa, thu hẹp trực tiếp kích thước tensor.
- **Vị trí cắt an toàn trên MobileFaceNet:** Trong mỗi khối *Inverted Residual* (`Conv 1×1 mở rộng` → `PReLU` → `DWConv 3×3` → `PReLU` → `Conv 1×1 thu gọn` + skip connection `Add`), **kênh mở rộng ở giữa** không nối vào nhánh `Add`, cho phép cắt đồng bộ cùng tập chỉ số kênh `keep_idx` trên cả 3 lớp nối tiếp mà không phá vỡ hình học residual.
- **Tiêu chí chấm điểm kết hợp dữ liệu và trọng số:**
  - Trên mạng Student có BatchNorm: $\text{Score}_c = |\gamma_c| \cdot \frac{1}{9}\|W_{\text{dw}}[c]\|_1$ (*Network Slimming*).
  - Trên mạng Pretrained `w600k_mbf` (đã gộp BN vào Conv): dùng **Activation-Weighted L2 Norm** đo trên 256 ảnh hiệu chuẩn:
    $$\text{Score}_c = \mathbb{E}_{x \sim \mathcal{D}_{\text{calib}}}\!\left[\overline{|a_c(x)|}\right] \cdot \left\|W_{\text{proj}}[:, c]\right\|_2$$
    Tiêu chí này xấp xỉ độ đóng góp bậc nhất của kênh $c$ vào biên độ đầu ra của khối trước khi cộng vào nhánh residual.
- **Ràng buộc phần cứng ESP32-S3:** Số kênh giữ lại luôn được làm tròn **chia hết cho 8** (và $\ge 16$ hoặc $32$) để không làm giảm hiệu suất đóng gói thanh ghi SIMD 128-bit của tập lệnh PIE.

### 4.3. Knowledge Distillation (Feature + Relational Cosine KD) & Self-Distillation
- **Khi huấn luyện Student thu gọn (`128-dim`) từ Teacher (`512-dim`):** Vì lớp chiếu $P: \mathbb{R}^{128} \to \mathbb{R}^{512}$ bị **gỡ bỏ khi xuất model**, nếu chỉ tối ưu $1 - \cos(P(\mathbf{z}_s), \mathbf{z}_t)$ thì hình học góc của riêng $\mathbf{z}_s$ chưa được ràng buộc chặt. Do đó ta bổ sung **Relational Cosine Distillation (RKD)** khớp trực tiếp ma trận tương đồng từng cặp trong batch $B$:
  $$\mathcal{L}_{\text{KD-total}} = 0.25\,\mathcal{L}_{\text{ArcFace}} + \lambda\big(1 - \cos(P(\mathbf{z}_s), \mathbf{z}_t)\big) + \beta\left\|\hat{Z}_s \hat{Z}_s^\top - \hat{Z}_t \hat{Z}_t^\top\right\|_F^2$$
- **Khi phục hồi mô hình Pretrained đã SVD + Pruned (Self-Distillation theo *Ef-QuantFace*):** Hai vector đầu ra đều là 512 chiều nên khớp trực tiếp không cần lớp chiếu:
  $$\mathcal{L}_{\text{SD}} = \big(1 - \cos(\mathbf{z}_{\text{comp}}, \mathbf{z}_{\text{orig}})\big) + 0.5\left\|\hat{\mathbf{z}}_{\text{comp}} - \hat{\mathbf{z}}_{\text{orig}}\right\|_2^2$$
  Vì bài toán tối ưu chỉ là phục hồi sai số cục bộ quanh điểm cực tiểu toàn cục đã học từ 600k ảnh, chỉ cần ~8,8k ảnh không cần nhãn lớp vẫn khôi phục độ chính xác rất nhanh.

### 4.4. Quantization-Aware Training (QAT) với STE Power-of-2 FakeQuant
Trong pha fine-tune cuối, ta chèn mô-đun giả lập lượng tử hóa đối xứng lũy thừa cơ số 2 (`STEInt8FakeQuant`):
$$\hat{x} = \text{clip}\!\left(\text{round}\!\left(\frac{x}{s}\right), -128, 127\right) \cdot s, \qquad s = 2^{\lceil \log_2(\max|x|/127) \rceil}$$
Lúc lan truyền ngược, áp dụng bộ ước lượng đi thẳng (*Straight-Through Estimator*): $\frac{\partial \mathcal{L}}{\partial x} \approx \frac{\partial \mathcal{L}}{\partial \hat{x}}$. Khi xuất ONNX, lớp bọc FakeQuant được tắt để tạo đồ thị FP32 sạch tương thích 100% với ESP-PPQ, trong khi trọng số đã thích nghi sẵn với dải động 8-bit.

### 4.5. Tối ưu cấp Hệ thống trên ESP32-S3 (System-Level TinyML)
1. **Early-Exit Frame Quality Gate (`main/quality_gate.hpp`):** Chạy trước `face.espdl` với chi phí $< 1\text{ ms}$ và 0 byte cấp phát heap, lọc bỏ các khung hình: (i) mặt quá nhỏ ($< 48\text{ px}$), (ii) góc xoay ngang cực đoan ($\text{yaw\_ratio} > 2.6$), (iii) quá tối/chói ($\bar{Y} \notin [35, 230]$), hoặc (iv) bị mờ chuyển động (năng lượng Laplacian $\frac{1}{N}\sum (\nabla^2 Y)^2 < 25$).
2. **INT8 Quantized Gallery (`FaceGalleryInt8` trong `main/face_db_flash.hpp`):** Lượng tử hóa vector mẫu đã chuẩn hóa sang `int8_t` ($q_i = \text{round}(127 \cdot t_i)$), tính cosine bằng tích vô hướng số nguyên `int32_t`. Giảm **4×** bộ nhớ mẫu cho 512 chiều (`2.048 B → 512 B/người`) và **16×** cho 128 chiều (`2.048 B → 128 B/người`) với sai số cosine chỉ `0,00284`.

---

## 5. Thiết kế Thực nghiệm và Kiểm chứng Chống Rò rỉ Dữ liệu

### 5.1. Nguồn dữ liệu và phân tách nghiêm ngặt
Toàn bộ thí nghiệm sử dụng bộ chuẩn công khai **LFW-funneled** (*Huang et al., UMass Amherst, 2007*; 13.233 ảnh / 5.749 danh tính) làm tập proxy nghiên cứu trên server:
- Tiền xử lý: lọc ảnh trùng bằng `SHA-256` + `dHash` (loại 5 ảnh trùng), căn chỉnh 112×112 bằng `SCRFD det_500m.onnx`.
- Phân tách **0% chồng lấn danh tính**:
  - `enroll` (`S1`): 30 người × 4 ảnh = 120 ảnh.
  - `val_enrolled` (`S2`): 357 lượt (30 người) & `val_unknown`: 300 lượt (300 người lạ).
  - `test_enrolled` (`S3`, khóa): 534 lượt (30 người) & `test_unknown` (khóa): 300 lượt (300 người lạ khác hẳn validation).
  - `calib`: 512 ảnh (512 người riêng) dùng duy nhất cho hiệu chuẩn PTQ INT8.
  - `kd_train`: 8.870 ảnh (4.557 người còn lại) dùng cho Distillation / QAT.

### 5.2. Kết quả Kiểm tra Chéo (Forensic Audit)
- **Trùng ảnh mức pixel (MD5):** `0` ảnh trùng giữa `kd_train` và toàn bộ 6 tập `enroll`, `val_enrolled`, `val_unknown`, `test_enrolled`, `test_unknown`, `calib`.
- **Trùng danh tính người đăng ký (cosine Teacher lớn nhất với `kd_train`):** `enroll` max `0.4255`, `val_enrolled` max `0.4195`, `test_enrolled` max `0.4850` (**0/1.011 ảnh** vượt ngưỡng `0.60`).

---

## 6. Kết quả Thực nghiệm và Phân tích Biện luận

### 6.1. Nhánh 1 — Ablation Study (Train từ đầu trên 8,8k ảnh, cùng kiến trúc `0.5× / 128d`)

| Phiên bản | Kỹ thuật | Params | MACs | `.espdl` | Peak RAM | Test INT8 TIR | Test INT8 FPIR | INT8 Gallery TIR |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| **Run A** | `0.5× / 128d` + ArcFace only ($\lambda=0$) | 283.744 | 59,1M | 409 KB | 392 KB | 56,55% (302/534) | 1,33% (4/300) | 56,74% |
| **Run B** | + **Knowledge Distillation** ($\lambda=1$ + RKD) | 283.744 | 59,1M | 408 KB | 392 KB | **68,73%** (367/534) | **0,67%** (2/300) | 68,73% |
| **Run C** | + **QAT** (STE INT8 fine-tune) | 283.744 | 59,1M | 408 KB | 392 KB | **69,85%** (373/534) | **0,67%** (2/300) | 69,66% |
| **Run D** | + **Structured Pruning 25%** + KD + QAT | **228.976** | **45,4M** | **352 KB** | **294 KB** | **73,78%** (394/534) | **1,00%** (3/300) | **73,78%** |

**Biện luận Nhánh 1:**
1. Trên cùng ngân sách dữ liệu (8,8k ảnh), mỗi kỹ thuật đều mang lại cải thiện đơn điệu rõ rệt: **KD tăng +12,18 đpt** và kéo FPIR xuống $\le 1\%$; **QAT + Structured Pruning** vừa giảm tiếp kích thước xuống còn **352 KB Flash / 45,4M MACs / 294 KB RAM**, vừa đẩy TIR lên **73,78%** (tổng tăng **+17,23 đpt** so với ArcFace thuần).
2. **INT8 Gallery (`128 B/người`, giảm 16×)** bảo toàn chính xác `0,00 đpt` sai khác trên cả Run B và Run D.
3. **Phát hiện nút thắt dữ liệu:** Dù giảm ~10–15× tài nguyên, train từ đầu trên 8,8k ảnh (nhỏ hơn ~70× so với 600k ảnh WebFace600K) chưa đủ để vượt ngưỡng triển khai thực tế $\ge 95\%$. Điều này biện minh trực tiếp cho việc chuyển sang Nhánh 2.

### 6.2. Nhánh 2 — Nén Trực tiếp trên Pretrained `w600k_mbf` (Giải pháp chốt `v0.2.0-Full`)

| Phiên bản | Params | MACs / ảnh | Flash `.espdl` | Val INT8 TIR / FPIR | Test INT8 TIR | Test INT8 FPIR | Nhầm ID | Suy giảm INT8 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| **Baseline FP32** | 3.400.448 | 440,4M | 13,0 MiB (ONNX) | 100,00% / 0,00% | 99,44% (531/534) | 0,00% (0/300) | 0/534 | — |
| **Baseline `v0.1.0`** (PTQ INT8) | 3.400.448 | 440,4M | 3,38 MiB | 100,00% / 0,00% | **99,81%** (533/534) | 0,00% (0/300) | 0/534 | -0,38 đpt |
| **`v0.2.0-SVD`** (SVD `r=128` + SD) | 2.259.712 (-33,5%) | 438,9M | 2,30 MiB (-31,9%) | 100,00% / 0,00% | **99,63%** (532/534) | **0,00%** (0/300) | 0/534 | **0,00 đpt** |
| **`v0.2.0-Full`** (SVD + **Prune 30%** + SD + QAT) | **1.702.632 (-49,9%)** | **307,4M (-30,2%)** | **1,76 MiB (-47,9%)** | **100,00% / 0,00%** | **99,63%** (532/534) | **1,00%** (3/300) | **0/534** | **+0,19 đpt** |

### 6.3. Phân tích sâu: Vì sao giảm 50% tham số mà TIR chỉ giảm 0,18 đpt?
Phân tích phân bố điểm cosine trên tập Test khóa làm lộ rõ bản chất toán học của quá trình nén:

| Mô hình | Genuine mean (`p05`) | Impostor mean (`max`) | **Separation Margin (`p05 − imp_max`)** | `TIR @ 0% FPIR` (FP32) | `ROC-AUC` |
|---|---:|---:|---:|---:|---:|
| **Baseline `v0.1.0`** (`3.40M`) | `0.7168` (`0.5912`) | `0.1563` (`0.3327`) | **`+0.2585`** | 99,81% | `0.99998` |
| **`v0.2.0-SVD`** (`2.26M`) | `0.7439` (`0.6105`) | `0.2160` (`0.4223`) | **`+0.1882`** (`-0.0703`) | 99,81% | `0.99993` |
| **`v0.2.0-Full`** (`1.70M`) | `0.7037` (`0.5600`) | `0.2175` (`0.3743`) | **`+0.1857`** (`-0.0728`) | 99,81% | `0.99996` |

**Biện luận hình học không gian đặc trưng:**
- Việc nén 50% tham số và 30% MACs **thực sự làm suy giảm độ phân tách** — biểu hiện ở việc **biên an toàn thu hẹp từ `+0.2585` xuống `+0.1857`**, điểm tương đồng trung bình của người lạ tăng từ `0.1563` lên `0.2175`, và ở chế độ INT8 có `3/300` người lạ vượt ngưỡng (`FPIR 1,00%`) so với `0/300` của bản gốc.
- Tuy nhiên, vì mô hình gốc `w600k_mbf` dư thừa dung lượng biểu diễn (*over-parameterized*) cho bài toán chấm công quy mô nhỏ (30–100 người), nên ngay cả sau khi biên an toàn co lại còn `+0.1857`, khoảng cách giữa người đúng và người lạ vẫn đủ lớn để giữ **TIR = 99,63%** và **ROC-AUC = 0.99996**. Đây là bằng chứng định lượng rõ ràng cho thấy **chiến lược nén trực tiếp từ Pretrained khai thác tối đa độ dư thừa của mạng lớn mà không phải trả giá bằng độ chính xác thực tế**.

---

## 7. Triển khai, Hạn chế Hiện tại và Hướng Phát triển

### 7.1. Đóng gói triển khai cho ESP32-S3
Toàn bộ sản phẩm được đóng gói thành dự án ESP-IDF v5.3+ hoàn chỉnh (`esp32s3_attendance_project.zip`, dung lượng **2,1 MB**) gồm:
- Mô hình `v0.2.0-Full` (`main/models/face.espdl`, **1,76 MiB**, nhúng dữ liệu tự kiểm thử `model->test()`, giữ nguyên `NHWC int8 exp=-7` và `NC 512 int8 exp=-5`).
- Căn chỉnh Umeyama C++ (`main/face_align.hpp`), lọc khung hình `Early-Exit` (`main/quality_gate.hpp`), lưu trữ & so khớp SPIFFS + `FaceGalleryInt8` (`main/face_db_flash.hpp`), và công cụ đồng bộ đăng ký từ tên file ảnh (`tools/sync_enroll_to_esp32s3.py`).

### 7.2. Hạn chế cần nêu trung thực và Bước xác nhận phần cứng
1. **Chưa đo trên phần cứng ESP32-S3 thật:** Cần nạp firmware lên board ESP32-S3 (khuyến nghị 16 MB Flash + 8 MB PSRAM + OV2640), xác nhận `model->test() == ESP_OK`, chạy `profile_memory()` và `profile_module()`, đo độ trễ `p50/p95` trên $\ge 100$ lượt sau 10 lượt làm nóng và kiểm tra chạy hoàn toàn ngoại tuyến.
2. **Dữ liệu proxy LFW & khác biệt detector:** Ngưỡng `0.3830` được hiệu chuẩn trên LFW với detector SCRFD; khi triển khai với camera OV2640 và detector MSR+MNP trên ESP32-S3, cần thu ảnh mẫu từ đúng camera thiết bị để hiệu chuẩn lại ngưỡng và xác nhận thứ tự 5 điểm landmark.
3. **Phạm vi mở rộng & bảo mật:** Hệ thống hiện chưa tích hợp chống giả mạo ảnh/video (anti-spoofing / liveness); khi mở rộng danh sách lên hàng trăm người, cần theo dõi lại tác động của việc thu hẹp biên tách lớp (`+0.1857`).
4. **Bản quyền trọng số:** Trọng số nền `w600k_mbf` thuộc gói InsightFace `buffalo_s` chỉ được sử dụng cho nghiên cứu và đồ án phi thương mại.

---

## Tài liệu Tham khảo
1. S. Chen et al., *"MobileFaceNets: Efficient CNNs for Accurate Real-Time Face Verification on Mobile Devices,"* CCBR, 2018.
2. G. B. Huang et al., *"Labeled Faces in the Wild: A Database for Studying Face Recognition in Unconstrained Environments,"* Univ. of Massachusetts, Amherst, Tech. Rep. 07-49, 2007.
3. Z. Liu et al., *"Learning Efficient Convolutional Networks through Network Slimming,"* ICCV, 2017.
4. F. Boutros et al., *"PocketNet: Extreme Lightweight Face Recognition Network using Neural Architecture Search and Multi-Step Knowledge Distillation,"* IEEE Access / CVPRW, 2022.
5. F. Boutros, N. Damer, A. Kuijper, *"QuantFace: Towards Lightweight Face Recognition by Synthetic Data Low-bit Quantization,"* ICPR, 2022; và *"Ef-QuantFace"*, 2023.
6. A. George et al., *"EdgeFace: Efficient Face Recognition Model for Edge Devices,"* IEEE Transactions on Biometrics, Behavior, and Identity Science (TBIOM), 2024.
7. Espressif Systems, *ESP-DL & ESP-PPQ Documentation (Model Quantization & Deployment on ESP32-S3)*.
