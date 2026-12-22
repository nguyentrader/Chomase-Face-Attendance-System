#include "sync.h"
#include "sync_config.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "nvs.h"

#if CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
#include "esp_crt_bundle.h"
#endif

#include "common_config.h"
#include "common_types.h"
#include "employee.h"
#include "network.h"
#include "rtc.h"
#include "storage.h"

static const char *TAG = "SYNC";

#define PSRAM_HTTP_BUF_SIZE  32768

static SemaphoreHandle_t s_buf_mutex = NULL;
static SemaphoreHandle_t s_sync_wake_sem = NULL;
static char *s_http_buf = NULL;
static employee_t *s_emp_scratch = NULL;
static attendance_record_t *s_att_scratch = NULL;

static httpd_handle_t s_httpd = NULL;
static sync_face_action_cb_t s_on_enroll_cb = NULL;
static sync_face_action_cb_t s_on_delete_cb = NULL;
static sync_photo_enroll_cb_t s_on_photo_enroll_cb = NULL;

static char s_webhook_url[192] = SYNC_DEFAULT_WEBHOOK_URL;
static volatile bool s_ntp_started = false;
static volatile bool s_ntp_synced = false;
static volatile bool s_last_webhook_ok = false;

/* =========================================================
 * EMBEDDED WEB DASHBOARD (Stored in Flash .rodata, 0 B RAM)
 * ========================================================= */

static const char DASHBOARD_HTML[] =
"<!DOCTYPE html><html lang='vi'><head><meta charset='utf-8'>"
"<meta name='viewport' content='width=device-width,initial-scale=1'>"
"<title>Chomase Face Attendance</title>"
"<style>"
":root{--bg:#0f172a;--card:#1e293b;--line:#334155;--txt:#f8fafc;--mut:#94a3b8;--ok:#22c55e;--out:#f59e0b;--err:#ef4444;--pri:#38bdf8}"
"*{box-sizing:border-box}body{margin:0;font-family:system-ui,-apple-system,sans-serif;background:var(--bg);color:var(--txt);padding:16px}"
".wrap{max-width:1080px;margin:0 auto}h1{font-size:1.35rem;margin:0 0 4px;color:var(--pri)}"
".sub{color:var(--mut);font-size:.88rem;margin-bottom:16px}"
".grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(210px,1fr));gap:12px;margin-bottom:16px}"
".card{background:var(--card);border:1px solid var(--line);border-radius:10px;padding:14px;margin-bottom:16px}"
".stat-k{color:var(--mut);font-size:.78rem;text-transform:uppercase}.stat-v{font-size:1.15rem;font-weight:700;margin-top:4px}"
"h2{font-size:1.02rem;margin:0 0 10px;display:flex;justify-content:space-between;align-items:center;flex-wrap:wrap;gap:8px}"
"form,.row{display:flex;gap:8px;flex-wrap:wrap}input{background:#0b1120;border:1px solid var(--line);color:var(--txt);padding:8px 10px;border-radius:6px;flex:1;min-width:130px}"
"button,a.btn{background:var(--pri);color:#082f49;border:none;padding:8px 14px;border-radius:6px;font-weight:600;cursor:pointer;text-decoration:none;font-size:.88rem}"
"button.sec{background:#334155;color:var(--txt)}button.del{background:#7f1d1d;color:#fecaca;padding:4px 9px;font-size:.78rem}"
"button.sm{padding:4px 9px;font-size:.78rem;margin-right:4px}"
".modes{display:flex;gap:14px;flex-wrap:wrap;margin:10px 0 6px;font-size:.88rem}.modes label{display:flex;align-items:center;gap:6px;cursor:pointer}"
"#upload_box,#batch_box,#edit_box{display:none;margin-top:8px;padding:10px;border:1px dashed var(--line);border-radius:8px;background:#0b1120}"
"#previews{display:flex;gap:8px;flex-wrap:wrap;margin-top:8px}#previews img{width:64px;height:64px;object-fit:cover;border-radius:6px;border:1px solid var(--line)}"
"select{background:#0b1120;border:1px solid var(--line);color:var(--txt);padding:8px 10px;border-radius:6px}"
".tbl-wrap{overflow-x:auto}table{width:100%;border-collapse:collapse;font-size:.88rem}"
"th,td{padding:9px 8px;border-bottom:1px solid var(--line);text-align:left}th{color:var(--mut);font-weight:600}"
".b{padding:2px 8px;border-radius:99px;font-size:.75rem;font-weight:700;display:inline-block}"
".b-in{background:#14532d;color:#86efac}.b-out{background:#78350f;color:#fde68a}.b-ok{background:#064e3b;color:#6ee7b7}.b-p{background:#334155;color:#cbd5e1}"
"#msg{margin-top:8px;font-size:.85rem;color:var(--ok)}"
"</style></head><body><div class='wrap'>"
"<h1>CHOMASE AI FACE ATTENDANCE (ESP32-S3)</h1>"
"<div class='sub'>Quản lý nhân viên & lịch sử chấm công thời gian thực (tự động cập nhật mỗi 3 giây)</div>"
"<div class='grid'>"
"<div class='card'><div class='stat-k'>Thời gian thiết bị (UTC+7)</div><div class='stat-v' id='st_time'>--</div></div>"
"<div class='card'><div class='stat-k'>Nhân viên / Lượt chấm</div><div class='stat-v' id='st_cnt'>0 / 0</div></div>"
"<div class='card'><div class='stat-k'>Chờ đồng bộ Webhook</div><div class='stat-v' id='st_pend'>0</div></div>"
"<div class='card'><div class='stat-k'>RAM trống (SRAM / PSRAM)</div><div class='stat-v' id='st_ram'>--</div></div>"
"</div>"
"<div class='card'><h2>Đăng ký Nhân viên & Khuôn mặt (Không cần train lại)</h2>"
"<form onsubmit='return enroll(event)'>"
"<div id='single_fields' class='row' style='width:100%'>"
"<input id='e_id' placeholder='Mã NV (VD: NV01)' maxlength='24'>"
"<input id='e_name' placeholder='Họ và tên (VD: Nguyen Van A)' maxlength='48'>"
"<input id='e_dept' placeholder='Phòng ban (VD: AIoT)' maxlength='24'>"
"</div>"
"<div class='modes'>"
"<label><input type='radio' name='emode' value='cam' checked onchange='toggleMode()'> Chụp 3 ảnh từ Camera</label>"
"<label><input type='radio' name='emode' value='file' onchange='toggleMode()'> Tải 1–3 ảnh từ máy</label>"
"<label><input type='radio' name='emode' value='batch' onchange='toggleMode()'> Nạp hàng loạt từ thư mục</label>"
"</div>"
"<div id='upload_box' style='width:100%'>"
"<input type='file' id='e_files' accept='image/*' multiple onchange='previewFiles()' style='width:100%;border:none;padding:2px'>"
"<div style='color:var(--mut);font-size:.78rem;margin-top:4px'>Trình duyệt tự thu gọn ảnh về 320x240 và gửi sang ESP32-S3 trích đặc trưng AI trực tiếp.</div>"
"<div id='previews'></div></div>"
"<div id='batch_box' style='width:100%'>"
"<input type='file' id='e_dir' webkitdirectory directory multiple onchange='previewBatch()' style='width:100%;border:none;padding:2px'>"
"<div id='batch_info' style='color:var(--mut);font-size:.8rem;margin-top:6px'>Chọn thư mục chứa ảnh: mỗi thư mục con = 1 Mã NV (VD: NV01/1.jpg, 2.jpg) hoặc thả thẳng NV01.jpg; kèm tùy chọn file employees.csv (employee_id,name,department).</div>"
"</div>"
"<button id='btn_enroll' type='submit' style='margin-top:8px'>Lưu & Chụp 3 ảnh trên Camera</button>"
"</form><div id='msg'></div></div>"
"<div class='card'><h2>Đồng bộ Webhook Server bên ngoài (HTTP POST JSON)</h2>"
"<div class='row'>"
"<input id='wh_url' placeholder='http://192.168.1.100:5000/api/attendance (để trống nếu chỉ dùng Web nội bộ)'>"
"<button onclick='saveWh()'>Lưu URL</button>"
"<button class='sec' onclick='syncNow()'>Đồng bộ ngay</button>"
"</div></div>"
"<div class='card'><h2>Lịch sử Chấm công Gần nhất <div><a class='btn' href='/api/attendance.csv'>Tải Excel (CSV)</a> <button class='sec sm' onclick='clearAtt()'>Xóa lịch sử</button></div></h2>"
"<div class='tbl-wrap'><table><thead><tr><th>#</th><th>Mã NV</th><th>Họ tên</th><th>Phòng ban</th><th>Chiều</th><th>Thời gian (UTC+7)</th><th>Sync</th></tr></thead>"
"<tbody id='tb_att'><tr><td colspan='7'>Đang tải...</td></tr></tbody></table></div></div>"
"<div class='card'><h2>Danh sách Nhân viên đã đăng ký</h2>"
"<div id='edit_box'>"
"<div style='font-weight:700;margin-bottom:8px;color:var(--pri)'>Chỉnh sửa thông tin nhân viên: <span id='ed_id_lbl'></span></div>"
"<div class='row'>"
"<input type='hidden' id='ed_id'>"
"<input id='ed_name' placeholder='Họ và tên' maxlength='48'>"
"<input id='ed_dept' placeholder='Phòng ban' maxlength='24'>"
"<select id='ed_act'><option value='1'>Đang hoạt động</option><option value='0'>Tạm khóa (nghỉ việc)</option></select>"
"<button onclick='saveEdit()'>Lưu thay đổi</button>"
"<button class='sec' onclick='closeEdit()'>Hủy</button>"
"</div></div>"
"<div class='tbl-wrap'><table><thead><tr><th>Mã NV</th><th>Họ tên</th><th>Phòng ban</th><th>Trạng thái</th><th>Thao tác</th></tr></thead>"
"<tbody id='tb_emp'><tr><td colspan='5'>Đang tải...</td></tr></tbody></table></div></div>"
"</div><script>"
"let g_emps=[];"
"function esc(s){return String(s||'').replace(/[&<>\"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','\"':'&quot;',\"'\":'&#39;'}[c]));}"
"async function loadAll(){"
"try{"
"const [st,att,emp]=await Promise.all([fetch('/api/status').then(r=>r.json()),fetch('/api/attendance').then(r=>r.json()),fetch('/api/employees').then(r=>r.json())]);"
"g_emps=emp;"
"document.getElementById('st_time').textContent=st.datetime+(st.ntp_synced?' (NTP)':' (Local)');"
"document.getElementById('st_cnt').textContent=st.emp_count+' NV / '+st.att_count+' lượt';"
"document.getElementById('st_pend').textContent=st.pending_count+' bản ghi';"
"document.getElementById('st_ram').textContent=st.free_internal_kb+' KB / '+st.free_psram_kb+' KB';"
"const wh=document.getElementById('wh_url');if(document.activeElement!==wh)wh.value=st.webhook_url||'';"
"document.getElementById('tb_att').innerHTML=att.length?att.map(r=>`<tr><td>${r.id}</td><td><b>${esc(r.employee_id)}</b></td><td>${esc(r.name)}</td><td>${esc(r.dept)}</td><td><span class='b ${r.dir==='IN'?'b-in':'b-out'}'>${r.dir}</span></td><td>${esc(r.datetime)}</td><td><span class='b ${r.synced?'b-ok':'b-p'}'>${r.synced?'SYNCED':'LOCAL'}</span></td></tr>`).join(''):'<tr><td colspan=\"7\">Chưa có dữ liệu chấm công</td></tr>';"
"document.getElementById('tb_emp').innerHTML=emp.length?emp.map((e,idx)=>`<tr><td><b>${esc(e.id)}</b></td><td>${esc(e.name)}</td><td>${esc(e.dept)}</td><td><span class='b ${e.active?'b-in':'b-p'}'>${e.active?'Hoạt động':'Đã khóa'}</span></td><td><button class='sec sm' onclick='openEdit(${idx})'>Sửa</button><button class='sec sm' onclick='pickReenroll(${idx})'>Đổi mặt</button><button class='del' onclick=\"delEmp('${esc(e.id)}')\">Xóa</button></td></tr>`).join(''):'<tr><td colspan=\"5\">Chưa có nhân viên</td></tr>';"
"}catch(e){}}"
"function openEdit(idx){const e=g_emps[idx];if(!e)return;ed_id.value=e.id;ed_id_lbl.textContent=e.id;ed_name.value=e.name;ed_dept.value=e.dept;ed_act.value=e.active?'1':'0';edit_box.style.display='block';edit_box.scrollIntoView({behavior:'smooth'});}"
"function closeEdit(){edit_box.style.display='none';}"
"async function saveEdit(){const p=new URLSearchParams({id:ed_id.value,name:ed_name.value.trim(),dept:ed_dept.value.trim()||'General',active:ed_act.value});"
"const r=await fetch('/api/update_emp?'+p.toString(),{method:'POST'});const j=await r.json();msg.style.color=j.ok?'var(--ok)':'var(--err)';msg.textContent=j.message||'Đã cập nhật!';closeEdit();loadAll();}"
"function pickReenroll(idx){const e=g_emps[idx];if(!e)return;e_id.value=e.id;e_name.value=e.name;e_dept.value=e.dept;document.querySelector('input[name=emode][value=file]').checked=true;toggleMode();window.scrollTo({top:0,behavior:'smooth'});msg.style.color='var(--pri)';msg.textContent='Đã điền sẵn '+e.id+' — chọn ảnh mới hoặc chuyển sang Camera để cập nhật khuôn mặt!';}"
"function toggleMode(){const m=document.querySelector('input[name=emode]:checked').value;"
"single_fields.style.display=(m==='batch')?'none':'flex';"
"upload_box.style.display=(m==='file')?'block':'none';"
"batch_box.style.display=(m==='batch')?'block':'none';"
"btn_enroll.textContent=m==='cam'?'Lưu & Chụp 3 ảnh trên Camera':(m==='file'?'Lưu & Trích xuất Khuôn mặt từ Ảnh':'Bắt đầu Nạp Hàng Loạt lên ESP32-S3');}"
"function previewFiles(){const pv=document.getElementById('previews');pv.innerHTML='';const fs=Array.from(e_files.files||[]).slice(0,3);"
"fs.forEach(f=>{const im=document.createElement('img');im.src=URL.createObjectURL(f);pv.appendChild(im);});}"
"function parseBatchFiles(fileList){let csvFile=null;const groups={};const imgRe=/\\.(jpg|jpeg|png|webp|bmp)$/i;"
"for(const f of fileList){const rp=(f.webkitRelativePath||f.name).replace(/\\\\/g,'/');const parts=rp.split('/');const base=parts[parts.length-1];"
"if(base.toLowerCase()==='employees.csv'){csvFile=f;continue;}if(!imgRe.test(base))continue;"
"const id=(parts.length>=3)?parts[1].trim():base.replace(imgRe,'').trim();if(!id)continue;"
"if(!groups[id])groups[id]=[];if(groups[id].length<3)groups[id].push(f);}return {csvFile,groups};}"
"function previewBatch(){const {csvFile,groups}=parseBatchFiles(Array.from(e_dir.files||[]));const ids=Object.keys(groups);"
"const totalImgs=ids.reduce((a,k)=>a+groups[k].length,0);"
"batch_info.textContent=ids.length?`Đã quét thấy ${ids.length} nhân viên (${totalImgs} ảnh)`+(csvFile?' + có file employees.csv':' (chưa có employees.csv, dùng tên thư mục/ảnh làm Tên)'):'Không tìm thấy ảnh hợp lệ trong thư mục!';}"
"async function parseCsvMap(csvFile){const mp={};if(!csvFile)return mp;const txt=(await csvFile.text()).replace(/^\\uFEFF/,'');"
"for(const line of txt.split(/\\r?\\n/)){if(!line.trim())continue;const cols=line.split(',').map(s=>s.trim().replace(/^\"|\"$/g,''));"
"if(!cols[0]||cols[0].toLowerCase()==='employee_id'||cols[0].toLowerCase()==='id')continue;"
"mp[cols[0]]={name:cols[1]||cols[0],dept:cols[2]||'General'};}return mp;}"
"function fileToRgb565(file){return new Promise((res,rej)=>{const im=new Image();const u=URL.createObjectURL(file);"
"im.onload=()=>{URL.revokeObjectURL(u);const c=document.createElement('canvas');c.width=320;c.height=240;const x=c.getContext('2d');"
"x.fillStyle='#000';x.fillRect(0,0,320,240);const s=Math.min(320/im.width,240/im.height);const dw=Math.round(im.width*s),dh=Math.round(im.height*s);"
"x.drawImage(im,Math.floor((320-dw)/2),Math.floor((240-dh)/2),dw,dh);const d=x.getImageData(0,0,320,240).data;"
"const out=new Uint8Array(320*240*2);for(let i=0,j=0;i<d.length;i+=4,j+=2){const p=((d[i]&0xF8)<<8)|((d[i+1]&0xFC)<<3)|(d[i+2]>>3);out[j]=(p>>8)&255;out[j+1]=p&255;}res(out);};"
"im.onerror=()=>{URL.revokeObjectURL(u);rej(new Error('Không đọc được ảnh'));};im.src=u;});}"
"async function enroll(ev){ev.preventDefault();const mode=document.querySelector('input[name=emode]:checked').value;const msg=document.getElementById('msg');msg.style.color='var(--pri)';"
"if(mode==='batch'){const {csvFile,groups}=parseBatchFiles(Array.from(e_dir.files||[]));const ids=Object.keys(groups);"
"if(!ids.length){msg.style.color='var(--err)';msg.textContent='Vui lòng chọn thư mục có ảnh nhân viên!';return false;}"
"btn_enroll.disabled=true;let okPeople=0,failImgs=0;"
"try{const meta=await parseCsvMap(csvFile);for(let pi=0;pi<ids.length;pi++){const id=ids[pi];const info=meta[id]||{name:id,dept:'General'};const fs=groups[id];let saved=false;"
"for(let i=0;i<fs.length;i++){msg.textContent=`[Nạp hàng loạt ${pi+1}/${ids.length}] ${id} (${info.name}) — ảnh ${i+1}/${fs.length}...`;"
"const raw=await fileToRgb565(fs[i]);const p=new URLSearchParams({id,name:info.name,dept:info.dept,idx:String(i),total:String(fs.length)});"
"const r=await fetch('/api/enroll_photo?'+p.toString(),{method:'POST',headers:{'Content-Type':'application/octet-stream'},body:raw});"
"const j=await r.json();if(j.ok)saved=true;else failImgs++;}if(saved)okPeople++;}"
"msg.style.color=okPeople?'var(--ok)':'var(--err)';msg.textContent=`Hoàn tất nạp hàng loạt: thành công ${okPeople}/${ids.length} nhân viên`+(failImgs?` (${failImgs} ảnh lỗi không thấy mặt)`:'')+'!';loadAll();"
"}catch(e){msg.style.color='var(--err)';msg.textContent='Lỗi nạp hàng loạt: '+e.message;}finally{btn_enroll.disabled=false;}return false;}"
"const id=e_id.value.trim(),name=e_name.value.trim(),dept=e_dept.value.trim()||'General';"
"if(!id||!name){msg.style.color='var(--err)';msg.textContent='Vui lòng nhập Mã NV và Họ tên!';return false;}"
"if(mode==='cam'){const p=new URLSearchParams({id,name,dept});const r=await fetch('/api/enroll?'+p.toString(),{method:'POST'});const j=await r.json();"
"msg.style.color=j.ok?'var(--ok)':'var(--err)';msg.textContent=j.message||'Đã gửi lệnh!';e_id.value='';e_name.value='';loadAll();return false;}"
"const files=Array.from(e_files.files||[]).slice(0,3);if(!files.length){msg.style.color='var(--err)';msg.textContent='Vui lòng chọn ít nhất 1 ảnh!';return false;}"
"btn_enroll.disabled=true;let okCount=0;"
"try{for(let i=0;i<files.length;i++){msg.textContent=`Đang gửi & phân tích ảnh ${i+1}/${files.length} trên ESP32-S3...`;"
"const raw=await fileToRgb565(files[i]);const p=new URLSearchParams({id,name,dept,idx:String(i),total:String(files.length)});"
"const r=await fetch('/api/enroll_photo?'+p.toString(),{method:'POST',headers:{'Content-Type':'application/octet-stream'},body:raw});"
"const j=await r.json();if(j.ok){okCount++;msg.style.color='var(--ok)';msg.textContent=j.message;}else{msg.style.color='var(--err)';msg.textContent=`Ảnh ${i+1}: `+j.message;}}"
"if(okCount>0){e_id.value='';e_name.value='';e_files.value='';document.getElementById('previews').innerHTML='';loadAll();}"
"}catch(e){msg.style.color='var(--err)';msg.textContent='Lỗi tải ảnh: '+e.message;}finally{btn_enroll.disabled=false;}return false;}"
"async function clearAtt(){if(!confirm('Xóa toàn bộ lịch sử chấm công (giữ nguyên danh sách nhân viên)?'))return;await fetch('/api/clear_att',{method:'POST'});loadAll();}"
"async function delEmp(id){if(!confirm('Xóa nhân viên & khuôn mặt '+id+'?'))return;await fetch('/api/delete_emp?id='+encodeURIComponent(id),{method:'POST'});loadAll();}"
"async function saveWh(){const u=document.getElementById('wh_url').value.trim();await fetch('/api/webhook?url='+encodeURIComponent(u),{method:'POST'});document.getElementById('msg').textContent='Đã lưu Webhook URL!';loadAll();}"
"async function syncNow(){await fetch('/api/sync_now',{method:'POST'});document.getElementById('msg').textContent='Đã kích hoạt đồng bộ!';setTimeout(loadAll,1000);}"
"loadAll();setInterval(loadAll,3000);"
"</script></body></html>";

/* =========================================================
 * STRING / JSON / URL HELPERS
 * ========================================================= */

static void url_decode(char *dst, size_t dst_cap, const char *src)
{
    size_t di = 0;
    for (size_t si = 0; src[si] != '\0' && di + 1 < dst_cap; si++) {
        if (src[si] == '+') {
            dst[di++] = ' ';
        } else if (src[si] == '%' && isxdigit((unsigned char)src[si + 1]) &&
                   isxdigit((unsigned char)src[si + 2])) {
            char hex[3] = {src[si + 1], src[si + 2], '\0'};
            dst[di++] = (char)strtol(hex, NULL, 16);
            si += 2;
        } else {
            dst[di++] = src[si];
        }
    }
    dst[di] = '\0';
}

static void json_escape_copy(char *dst, size_t dst_cap, const char *src)
{
    size_t di = 0;
    for (size_t si = 0; src && src[si] != '\0' && di + 2 < dst_cap; si++) {
        char c = src[si];
        if (c == '"' || c == '\\') {
            dst[di++] = '\\';
            dst[di++] = c;
        } else if ((unsigned char)c >= 0x20) {
            dst[di++] = c;
        }
    }
    dst[di] = '\0';
}

static void format_timestamp_local(int64_t ts_utc, char *out_buf, size_t cap)
{
    rtc_datetime_t dt;
    if (rtc_timestamp_to_datetime(ts_utc, &dt) == ESP_OK) {
        snprintf(out_buf, cap, "%02u-%02u-%04u %02u:%02u:%02u",
                 (unsigned)dt.day, (unsigned)dt.month, (unsigned)dt.year,
                 (unsigned)dt.hour, (unsigned)dt.minute, (unsigned)dt.second);
    } else {
        snprintf(out_buf, cap, "%lld", (long long)ts_utc);
    }
}

/* =========================================================
 * SNTP TIME SYNC
 * ========================================================= */

static void on_sntp_time_sync(struct timeval *tv)
{
    if (tv != NULL) {
        rtc_set_timestamp((int64_t)tv->tv_sec);
        s_ntp_synced = true;
        rtc_datetime_t dt;
        if (rtc_get_datetime(&dt) == ESP_OK) {
            ESP_LOGI(TAG, "NTP synchronized! Vietnam time: %02u-%02u-%04u %02u:%02u:%02u",
                     (unsigned)dt.day, (unsigned)dt.month, (unsigned)dt.year,
                     (unsigned)dt.hour, (unsigned)dt.minute, (unsigned)dt.second);
        }
    }
}

static void start_sntp_once(void)
{
    if (s_ntp_started) {
        return;
    }
    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, SYNC_NTP_SERVER_PRIMARY);
    esp_sntp_setservername(1, SYNC_NTP_SERVER_SECONDARY);
    sntp_set_time_sync_notification_cb(on_sntp_time_sync);
    esp_sntp_init();
    s_ntp_started = true;
    ESP_LOGI(TAG, "SNTP client started (%s, %s)", SYNC_NTP_SERVER_PRIMARY, SYNC_NTP_SERVER_SECONDARY);
}

/* =========================================================
 * BUILT-IN WEB DASHBOARD HTTP HANDLERS
 * ========================================================= */

static esp_err_t http_get_root(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, DASHBOARD_HTML, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t http_get_status(httpd_req_t *req)
{
    char dt_str[32] = "00-00-0000 00:00:00";
    rtc_datetime_t dt;
    if (rtc_get_datetime(&dt) == ESP_OK) {
        snprintf(dt_str, sizeof(dt_str), "%02u-%02u-%04u %02u:%02u:%02u",
                 (unsigned)dt.day, (unsigned)dt.month, (unsigned)dt.year,
                 (unsigned)dt.hour, (unsigned)dt.minute, (unsigned)dt.second);
    }

    char ip_str[24] = "0.0.0.0";
    esp_netif_ip_info_t ip_info;
    if (network_get_ip_info(&ip_info) == ESP_OK) {
        snprintf(ip_str, sizeof(ip_str), IPSTR, IP2STR(&ip_info.ip));
    }

    char wh_esc[220];
    json_escape_copy(wh_esc, sizeof(wh_esc), s_webhook_url);

    char resp[640];
    snprintf(
        resp, sizeof(resp),
        "{\"device\":\"%s\",\"datetime\":\"%s\",\"ntp_synced\":%s,\"ip\":\"%s\","
        "\"free_internal_kb\":%u,\"free_psram_kb\":%u,"
        "\"emp_count\":%u,\"att_count\":%u,\"pending_count\":%u,"
        "\"webhook_url\":\"%s\",\"webhook_ok\":%s}",
        CHOMASE_DEVICE_NAME,
        dt_str,
        s_ntp_synced ? "true" : "false",
        ip_str,
        (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
        (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
        (unsigned)storage_get_employee_count(),
        (unsigned)storage_get_attendance_count(),
        (unsigned)storage_get_pending_count(),
        wh_esc,
        s_last_webhook_ok ? "true" : "false"
    );

    httpd_resp_set_type(req, "application/json; charset=utf-8");
    return httpd_resp_send(req, resp, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t http_get_employees(httpd_req_t *req)
{
    if (xSemaphoreTake(s_buf_mutex, pdMS_TO_TICKS(2000)) != pdTRUE) {
        return httpd_resp_send_500(req);
    }

    size_t n = storage_list_employees(s_emp_scratch, CHOMASE_MAX_EMPLOYEES);
    size_t off = 0;
    off += (size_t)snprintf(s_http_buf + off, PSRAM_HTTP_BUF_SIZE - off, "[");

    for (size_t i = 0; i < n && off + 256 < PSRAM_HTTP_BUF_SIZE; i++) {
        char id_e[72], name_e[140], dept_e[72];
        json_escape_copy(id_e, sizeof(id_e), s_emp_scratch[i].employee_id);
        json_escape_copy(name_e, sizeof(name_e), s_emp_scratch[i].name);
        json_escape_copy(dept_e, sizeof(dept_e), s_emp_scratch[i].department);

        off += (size_t)snprintf(
            s_http_buf + off, PSRAM_HTTP_BUF_SIZE - off,
            "%s{\"id\":\"%s\",\"name\":\"%s\",\"dept\":\"%s\",\"active\":%s}",
            (i > 0) ? "," : "",
            id_e, name_e, dept_e,
            s_emp_scratch[i].is_active ? "true" : "false"
        );
    }
    off += (size_t)snprintf(s_http_buf + off, PSRAM_HTTP_BUF_SIZE - off, "]");

    httpd_resp_set_type(req, "application/json; charset=utf-8");
    esp_err_t ret = httpd_resp_send(req, s_http_buf, (ssize_t)off);
    xSemaphoreGive(s_buf_mutex);
    return ret;
}

static esp_err_t http_get_attendance(httpd_req_t *req)
{
    if (xSemaphoreTake(s_buf_mutex, pdMS_TO_TICKS(2000)) != pdTRUE) {
        return httpd_resp_send_500(req);
    }

    size_t n = storage_get_recent_attendance(s_att_scratch, 60);
    size_t off = 0;
    off += (size_t)snprintf(s_http_buf + off, PSRAM_HTTP_BUF_SIZE - off, "[");

    for (size_t i = 0; i < n && off + 320 < PSRAM_HTTP_BUF_SIZE; i++) {
        const attendance_record_t *r = &s_att_scratch[i];
        employee_t emp;
        memset(&emp, 0, sizeof(emp));
        if (employee_get(r->employee_id, &emp) != ESP_OK) {
            snprintf(emp.name, sizeof(emp.name), "%s", r->employee_id);
            snprintf(emp.department, sizeof(emp.department), "General");
        }

        char id_e[72], name_e[140], dept_e[72], dt_str[32];
        json_escape_copy(id_e, sizeof(id_e), r->employee_id);
        json_escape_copy(name_e, sizeof(name_e), emp.name);
        json_escape_copy(dept_e, sizeof(dept_e), emp.department);
        format_timestamp_local(r->timestamp, dt_str, sizeof(dt_str));

        off += (size_t)snprintf(
            s_http_buf + off, PSRAM_HTTP_BUF_SIZE - off,
            "%s{\"id\":%lu,\"employee_id\":\"%s\",\"name\":\"%s\",\"dept\":\"%s\","
            "\"dir\":\"%s\",\"timestamp\":%lld,\"datetime\":\"%s\",\"synced\":%s}",
            (i > 0) ? "," : "",
            (unsigned long)r->record_id,
            id_e, name_e, dept_e,
            (r->direction == ATTENDANCE_DIRECTION_IN) ? "IN" : "OUT",
            (long long)r->timestamp,
            dt_str,
            (r->sync_status == SYNC_STATUS_SUCCESS) ? "true" : "false"
        );
    }
    off += (size_t)snprintf(s_http_buf + off, PSRAM_HTTP_BUF_SIZE - off, "]");

    httpd_resp_set_type(req, "application/json; charset=utf-8");
    esp_err_t ret = httpd_resp_send(req, s_http_buf, (ssize_t)off);
    xSemaphoreGive(s_buf_mutex);
    return ret;
}

static esp_err_t http_get_attendance_csv(httpd_req_t *req)
{
    if (xSemaphoreTake(s_buf_mutex, pdMS_TO_TICKS(2000)) != pdTRUE) {
        return httpd_resp_send_500(req);
    }

    size_t n = storage_get_recent_attendance(s_att_scratch, 200);
    size_t off = 0;
    /* UTF-8 BOM so Microsoft Excel displays Vietnamese names properly */
    off += (size_t)snprintf(
        s_http_buf + off, PSRAM_HTTP_BUF_SIZE - off,
        "\xEF\xBB\xBFrecord_id,employee_id,name,department,direction,datetime_utc7,timestamp_utc,sync_status\r\n"
    );

    for (size_t i = 0; i < n && off + 240 < PSRAM_HTTP_BUF_SIZE; i++) {
        const attendance_record_t *r = &s_att_scratch[i];
        employee_t emp;
        memset(&emp, 0, sizeof(emp));
        if (employee_get(r->employee_id, &emp) != ESP_OK) {
            snprintf(emp.name, sizeof(emp.name), "%s", r->employee_id);
            snprintf(emp.department, sizeof(emp.department), "General");
        }
        char dt_str[32];
        format_timestamp_local(r->timestamp, dt_str, sizeof(dt_str));

        off += (size_t)snprintf(
            s_http_buf + off, PSRAM_HTTP_BUF_SIZE - off,
            "%lu,\"%s\",\"%s\",\"%s\",%s,%s,%lld,%s\r\n",
            (unsigned long)r->record_id,
            r->employee_id,
            emp.name,
            emp.department,
            (r->direction == ATTENDANCE_DIRECTION_IN) ? "IN" : "OUT",
            dt_str,
            (long long)r->timestamp,
            (r->sync_status == SYNC_STATUS_SUCCESS) ? "SYNCED" : "LOCAL"
        );
    }

    httpd_resp_set_type(req, "text/csv; charset=utf-8");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"chomase_attendance.csv\"");
    esp_err_t ret = httpd_resp_send(req, s_http_buf, (ssize_t)off);
    xSemaphoreGive(s_buf_mutex);
    return ret;
}

static esp_err_t http_post_enroll(httpd_req_t *req)
{
    char query[256] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) {
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"message\":\"Thiếu tham số!\"}");
    }

    char raw_id[48] = {0}, raw_name[96] = {0}, raw_dept[48] = {0};
    char id[COMMON_EMPLOYEE_ID_LENGTH] = {0};
    char name[COMMON_EMPLOYEE_NAME_LENGTH] = {0};
    char dept[COMMON_DEPARTMENT_LENGTH] = {0};

    httpd_query_key_value(query, "id", raw_id, sizeof(raw_id));
    httpd_query_key_value(query, "name", raw_name, sizeof(raw_name));
    httpd_query_key_value(query, "dept", raw_dept, sizeof(raw_dept));

    url_decode(id, sizeof(id), raw_id);
    url_decode(name, sizeof(name), raw_name);
    url_decode(dept, sizeof(dept), raw_dept);

    if (id[0] == '\0') {
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"message\":\"Mã nhân viên không hợp lệ!\"}");
    }

    storage_ensure_employee(id, name[0] ? name : id, dept[0] ? dept : "General");
    if (s_on_enroll_cb) {
        s_on_enroll_cb(id);
    }

    httpd_resp_set_type(req, "application/json; charset=utf-8");
    return httpd_resp_sendstr(
        req,
        "{\"ok\":true,\"message\":\"Đã lưu hồ sơ! Hãy nhìn thẳng vào Camera ESP32-S3 để chụp 3 mẫu khuôn mặt.\"}"
    );
}

static esp_err_t http_post_enroll_photo(httpd_req_t *req)
{
    static const size_t EXPECTED_BYTES = 320 * 240 * 2;
    char query[256] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) {
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"message\":\"Thieu tham so!\"}");
    }

    char raw_id[48] = {0}, raw_name[96] = {0}, raw_dept[48] = {0};
    char raw_idx[8] = {0}, raw_total[8] = {0};
    char id[COMMON_EMPLOYEE_ID_LENGTH] = {0};
    char name[COMMON_EMPLOYEE_NAME_LENGTH] = {0};
    char dept[COMMON_DEPARTMENT_LENGTH] = {0};

    httpd_query_key_value(query, "id", raw_id, sizeof(raw_id));
    httpd_query_key_value(query, "name", raw_name, sizeof(raw_name));
    httpd_query_key_value(query, "dept", raw_dept, sizeof(raw_dept));
    httpd_query_key_value(query, "idx", raw_idx, sizeof(raw_idx));
    httpd_query_key_value(query, "total", raw_total, sizeof(raw_total));

    url_decode(id, sizeof(id), raw_id);
    url_decode(name, sizeof(name), raw_name);
    url_decode(dept, sizeof(dept), raw_dept);

    int idx = raw_idx[0] ? atoi(raw_idx) : 0;
    int total = raw_total[0] ? atoi(raw_total) : 1;
    if (total < 1) total = 1;

    if (id[0] == '\0' || req->content_len != EXPECTED_BYTES) {
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"message\":\"Du lieu anh 320x240 khong hop le!\"}");
    }

    uint8_t *img_buf = (uint8_t *)heap_caps_malloc(EXPECTED_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!img_buf) {
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"message\":\"Khong du PSRAM nhan anh!\"}");
    }

    size_t received = 0;
    while (received < EXPECTED_BYTES) {
        int r = httpd_req_recv(req, (char *)(img_buf + received), EXPECTED_BYTES - received);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (r <= 0) {
            heap_caps_free(img_buf);
            httpd_resp_set_type(req, "application/json");
            return httpd_resp_sendstr(req, "{\"ok\":false,\"message\":\"Loi truyen anh qua Wi-Fi!\"}");
        }
        received += (size_t)r;
    }

    char ai_msg[96] = "Khong xu ly duoc anh";
    bool ok = false;
    if (s_on_photo_enroll_cb) {
        ok = s_on_photo_enroll_cb(
            id, img_buf, 320, 240,
            (idx == 0), (idx + 1 >= total),
            ai_msg, sizeof(ai_msg)
        );
    }
    heap_caps_free(img_buf);

    if (ok) {
        storage_ensure_employee(id, name[0] ? name : id, dept[0] ? dept : "General");
    }

    char msg_esc[140], resp[220];
    json_escape_copy(msg_esc, sizeof(msg_esc), ai_msg);
    snprintf(resp, sizeof(resp), "{\"ok\":%s,\"message\":\"%s\"}", ok ? "true" : "false", msg_esc);

    httpd_resp_set_type(req, "application/json; charset=utf-8");
    return httpd_resp_sendstr(req, resp);
}

static esp_err_t http_post_update_emp(httpd_req_t *req)
{
    char query[320] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) {
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"message\":\"Thieu tham so!\"}");
    }

    char raw_id[48] = {0}, raw_name[96] = {0}, raw_dept[48] = {0}, raw_act[16] = {0};
    char id[COMMON_EMPLOYEE_ID_LENGTH] = {0};
    char name[COMMON_EMPLOYEE_NAME_LENGTH] = {0};
    char dept[COMMON_DEPARTMENT_LENGTH] = {0};

    httpd_query_key_value(query, "id", raw_id, sizeof(raw_id));
    httpd_query_key_value(query, "name", raw_name, sizeof(raw_name));
    httpd_query_key_value(query, "dept", raw_dept, sizeof(raw_dept));
    httpd_query_key_value(query, "active", raw_act, sizeof(raw_act));

    url_decode(id, sizeof(id), raw_id);
    url_decode(name, sizeof(name), raw_name);
    url_decode(dept, sizeof(dept), raw_dept);

    employee_t emp;
    memset(&emp, 0, sizeof(emp));
    if (id[0] == '\0' || employee_get(id, &emp) != ESP_OK) {
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"message\":\"Khong tim thay nhan vien!\"}");
    }

    if (name[0] != '\0') {
        snprintf(emp.name, sizeof(emp.name), "%s", name);
    }
    if (dept[0] != '\0') {
        snprintf(emp.department, sizeof(emp.department), "%s", dept);
    }
    if (raw_act[0] != '\0') {
        emp.is_active = (raw_act[0] == '1' || strcmp(raw_act, "true") == 0);
    }

    esp_err_t err = employee_update(&emp);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    return httpd_resp_sendstr(
        req,
        (err == ESP_OK)
            ? "{\"ok\":true,\"message\":\"Đã cập nhật thông tin nhân viên thành công!\"}"
            : "{\"ok\":false,\"message\":\"Lỗi lưu thông tin nhân viên!\"}"
    );
}

static esp_err_t http_post_clear_att(httpd_req_t *req)
{
    storage_clear_attendance();
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

static esp_err_t http_post_delete_emp(httpd_req_t *req)
{
    char query[128] = {0};
    char raw_id[48] = {0};
    char id[COMMON_EMPLOYEE_ID_LENGTH] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        httpd_query_key_value(query, "id", raw_id, sizeof(raw_id));
        url_decode(id, sizeof(id), raw_id);
    }

    if (id[0] != '\0') {
        storage_remove_employee(id);
        if (s_on_delete_cb) {
            s_on_delete_cb(id);
        }
    }

    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

static esp_err_t http_post_webhook(httpd_req_t *req)
{
    char query[256] = {0};
    char raw_url[220] = {0};
    char decoded_url[192] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        httpd_query_key_value(query, "url", raw_url, sizeof(raw_url));
        url_decode(decoded_url, sizeof(decoded_url), raw_url);
    }
    sync_set_webhook_url(decoded_url);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

static esp_err_t http_post_sync_now(httpd_req_t *req)
{
    sync_notify_new_record();
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

static esp_err_t start_web_server(void)
{
    if (s_httpd != NULL) {
        return ESP_OK;
    }

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = SYNC_WEB_SERVER_PORT;
    config.stack_size = 5120;
    config.max_open_sockets = 4;
    config.max_uri_handlers = 14;
    config.recv_wait_timeout = 15;
    config.lru_purge_enable = true;

    esp_err_t ret = httpd_start(&s_httpd, &config);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start Web Server: %s", esp_err_to_name(ret));
        return ret;
    }

    static const httpd_uri_t uris[] = {
        {.uri = "/",                   .method = HTTP_GET,  .handler = http_get_root,           .user_ctx = NULL},
        {.uri = "/api/status",         .method = HTTP_GET,  .handler = http_get_status,         .user_ctx = NULL},
        {.uri = "/api/employees",      .method = HTTP_GET,  .handler = http_get_employees,      .user_ctx = NULL},
        {.uri = "/api/attendance",     .method = HTTP_GET,  .handler = http_get_attendance,     .user_ctx = NULL},
        {.uri = "/api/attendance.csv", .method = HTTP_GET,  .handler = http_get_attendance_csv, .user_ctx = NULL},
        {.uri = "/api/enroll",         .method = HTTP_POST, .handler = http_post_enroll,        .user_ctx = NULL},
        {.uri = "/api/enroll_photo",   .method = HTTP_POST, .handler = http_post_enroll_photo,  .user_ctx = NULL},
        {.uri = "/api/update_emp",     .method = HTTP_POST, .handler = http_post_update_emp,    .user_ctx = NULL},
        {.uri = "/api/delete_emp",     .method = HTTP_POST, .handler = http_post_delete_emp,    .user_ctx = NULL},
        {.uri = "/api/clear_att",      .method = HTTP_POST, .handler = http_post_clear_att,     .user_ctx = NULL},
        {.uri = "/api/webhook",        .method = HTTP_POST, .handler = http_post_webhook,       .user_ctx = NULL},
        {.uri = "/api/sync_now",       .method = HTTP_POST, .handler = http_post_sync_now,      .user_ctx = NULL},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(s_httpd, &uris[i]);
    }

    ESP_LOGI(TAG, "Built-in Web Dashboard listening on port %d", SYNC_WEB_SERVER_PORT);
    return ESP_OK;
}

/* =========================================================
 * EXTERNAL WEBHOOK HTTP POST PUSH
 * ========================================================= */

static void push_pending_to_webhook(void)
{
    if (!network_is_connected() || s_webhook_url[0] == '\0') {
        return;
    }

    if (xSemaphoreTake(s_buf_mutex, pdMS_TO_TICKS(2000)) != pdTRUE) {
        return;
    }

    size_t n = storage_get_pending_attendance(s_att_scratch, CHOMASE_SYNC_BATCH_SIZE);
    if (n == 0) {
        xSemaphoreGive(s_buf_mutex);
        return;
    }

    uint32_t synced_ids[CHOMASE_SYNC_BATCH_SIZE];
    size_t off = 0;
    off += (size_t)snprintf(
        s_http_buf + off, PSRAM_HTTP_BUF_SIZE - off,
        "{\"device_id\":\"%s\",\"records\":[", CHOMASE_DEVICE_NAME
    );

    for (size_t i = 0; i < n && off + 320 < PSRAM_HTTP_BUF_SIZE; i++) {
        const attendance_record_t *r = &s_att_scratch[i];
        synced_ids[i] = r->record_id;

        employee_t emp;
        memset(&emp, 0, sizeof(emp));
        if (employee_get(r->employee_id, &emp) != ESP_OK) {
            snprintf(emp.name, sizeof(emp.name), "%s", r->employee_id);
            snprintf(emp.department, sizeof(emp.department), "General");
        }

        char id_e[72], name_e[140], dept_e[72], dt_str[32];
        json_escape_copy(id_e, sizeof(id_e), r->employee_id);
        json_escape_copy(name_e, sizeof(name_e), emp.name);
        json_escape_copy(dept_e, sizeof(dept_e), emp.department);
        format_timestamp_local(r->timestamp, dt_str, sizeof(dt_str));

        off += (size_t)snprintf(
            s_http_buf + off, PSRAM_HTTP_BUF_SIZE - off,
            "%s{\"record_id\":%lu,\"employee_id\":\"%s\",\"name\":\"%s\","
            "\"department\":\"%s\",\"direction\":\"%s\","
            "\"timestamp\":%lld,\"datetime\":\"%s\"}",
            (i > 0) ? "," : "",
            (unsigned long)r->record_id,
            id_e, name_e, dept_e,
            (r->direction == ATTENDANCE_DIRECTION_IN) ? "IN" : "OUT",
            (long long)r->timestamp,
            dt_str
        );
    }
    off += (size_t)snprintf(s_http_buf + off, PSRAM_HTTP_BUF_SIZE - off, "]}");

    esp_http_client_config_t cfg = {
        .url = s_webhook_url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = CHOMASE_NETWORK_TIMEOUT_MS,
#if CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
        .crt_bundle_attach = esp_crt_bundle_attach,
#endif
    };

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (client) {
        esp_http_client_set_header(client, "Content-Type", "application/json");
        esp_http_client_set_post_field(client, s_http_buf, (int)off);
        esp_err_t err = esp_http_client_perform(client);
        int status = esp_http_client_get_status_code(client);
        esp_http_client_cleanup(client);

        if (err == ESP_OK && status >= 200 && status < 300) {
            storage_mark_synced(synced_ids, n, SYNC_STATUS_SUCCESS);
            s_last_webhook_ok = true;
            ESP_LOGI(TAG, "Synced %u attendance record(s) to %s (HTTP %d)",
                     (unsigned)n, s_webhook_url, status);
        } else {
            s_last_webhook_ok = false;
            ESP_LOGW(TAG, "Webhook push failed (%s, HTTP %d) -> will retry",
                     esp_err_to_name(err), status);
        }
    }

    xSemaphoreGive(s_buf_mutex);
}

/* =========================================================
 * BACKGROUND SYNC WORKER TASK
 * ========================================================= */

static void sync_worker_task(void *arg)
{
    (void)arg;
    while (true) {
        if (network_is_connected()) {
            start_sntp_once();
            if (s_httpd == NULL) {
                start_web_server();
            }
            push_pending_to_webhook();
        }

        /* Wake either on new check-in notification or every 10 seconds */
        xSemaphoreTake(s_sync_wake_sem, pdMS_TO_TICKS(10000));
    }
}

/* =========================================================
 * PUBLIC API
 * ========================================================= */

esp_err_t sync_init(
    sync_face_action_cb_t on_web_enroll_cb,
    sync_face_action_cb_t on_web_delete_cb,
    sync_photo_enroll_cb_t on_web_photo_enroll_cb
)
{
    s_on_enroll_cb = on_web_enroll_cb;
    s_on_delete_cb = on_web_delete_cb;
    s_on_photo_enroll_cb = on_web_photo_enroll_cb;

    s_buf_mutex = xSemaphoreCreateMutex();
    s_sync_wake_sem = xSemaphoreCreateBinary();
    s_http_buf = (char *)heap_caps_malloc(PSRAM_HTTP_BUF_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_emp_scratch = (employee_t *)heap_caps_calloc(
        CHOMASE_MAX_EMPLOYEES, sizeof(employee_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
    );
    s_att_scratch = (attendance_record_t *)heap_caps_calloc(
        200, sizeof(attendance_record_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
    );

    if (!s_buf_mutex || !s_sync_wake_sem || !s_http_buf || !s_emp_scratch || !s_att_scratch) {
        ESP_LOGE(TAG, "Failed to allocate PSRAM sync buffers");
        return ESP_ERR_NO_MEM;
    }

    /* Load saved webhook URL from NVS if present */
    nvs_handle_t h;
    if (nvs_open(CHOMASE_STORAGE_NAMESPACE, NVS_READONLY, &h) == ESP_OK) {
        size_t len = sizeof(s_webhook_url);
        nvs_get_str(h, "webhook_url", s_webhook_url, &len);
        nvs_close(h);
    }

    BaseType_t ok = xTaskCreatePinnedToCore(
        sync_worker_task, "sync_task", 5120, NULL, 3, NULL, 0
    );
    return (ok == pdPASS) ? ESP_OK : ESP_ERR_NO_MEM;
}

void sync_notify_new_record(void)
{
    if (s_sync_wake_sem) {
        xSemaphoreGive(s_sync_wake_sem);
    }
}

esp_err_t sync_set_webhook_url(const char *url)
{
    snprintf(s_webhook_url, sizeof(s_webhook_url), "%s", url ? url : "");
    nvs_handle_t h;
    if (nvs_open(CHOMASE_STORAGE_NAMESPACE, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, "webhook_url", s_webhook_url);
        nvs_commit(h);
        nvs_close(h);
    }
    ESP_LOGI(TAG, "Webhook URL updated: '%s'", s_webhook_url);
    sync_notify_new_record();
    return ESP_OK;
}

void sync_get_webhook_url(char *out_url, size_t max_len)
{
    if (out_url && max_len > 0) {
        snprintf(out_url, max_len, "%s", s_webhook_url);
    }
}

bool sync_is_ntp_synced(void)
{
    return s_ntp_synced;
}

bool sync_is_web_running(void)
{
    return s_httpd != NULL;
}

bool sync_is_webhook_ok(void)
{
    return s_last_webhook_ok;
}
