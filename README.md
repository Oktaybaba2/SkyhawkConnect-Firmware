# 🔌 SkyhawkConnect ESP32-C3 Super Mini / ESP32 7/24 Köprü Firmware

Bu depo, işyerinizdeki tüm bilgisayarlar kapalıyken bile uzaktan **Wake-on-LAN (Magic Packet)** göndermek ve (opsiyonel olarak) anakartın güç tuşuna (`PWR_SW`) fiziksel basmak için geliştirilen **SkyhawkConnect Donanım Köprüsü** kaynak kodlarını ve OTA `.bin` sürümlerini içerir.

---

## ✨ Özellikler
- **Tam ESP32-C3 Super Mini Desteği:** Kartı otomatik tanır (`BOOT = GPIO 9`, Yerleşik LED = `GPIO 8`, Röle = `GPIO 4`, `WiFi.setSleep(false)` kararlılık modu). Ayrıca klasik **ESP32 DevKit** ve kablolu **WT32-ETH01 (`#define USE_WT32_ETH01 1`)** ile de çalışır.
- **Sıfır Kütüphane:** Harici hiçbir Arduino kütüphanesi kurmanız gerekmez.
- **7/24 Özel Yerel Web Yönetim Paneli (`http://skyhawk-bridge.local` veya `http://192.168.x.x`):**
  - İlk kurulumda **`Skyhawk-Bridge-Setup`** (`http://192.168.4.1`) AP modu açılır.
  - Wi-Fi tarama, şifre & **Statik IP** ayarlama, opsiyonel Panel Giriş Şifresi.
  - **Kayıtlı Cihazlar (10 PC'ye kadar):** ESP32 kendi içinden yerel ağı tarayıp (`/api/lan_identity`) açık SkyhawkConnect PC'leri bulur; internet kesik olsa bile yerel panelden **`⚡ Uyandır`** yapabilirsiniz.
  - **GitHub Kablosuz OTA Güncelleme:** Web panelindeki **"🚀 GitHub OTA"** sekmesinden tek tıkla yeni `.bin` indirip flashlayabilirsiniz veya yerel `.bin` yükleyebilirsiniz.

---

## 🚀 Arduino IDE ile ESP32-C3 Super Mini Yükleme Ayarları
1. **Board:** `ESP32C3 Dev Module` (veya `NOLOGO ESP32C3 Super Mini`)
2. **USB CDC On Boot:** `Enabled` *(Seri monitör görmek için)*
3. **Partition Scheme:** `Minimal SPIFFS (1.9MB APP with OTA/190KB SPIFFS)` *(OTA destekli geniş uygulama alanı önerilir)*
4. Karta yükledikten sonra telefon/PC ile **`Skyhawk-Bridge-Setup`** Wi-Fi ağına bağlanın (`http://192.168.4.1`).
5. Ayarları sıfırlamak için kartın üzerindeki **`BOOT`** tuşuna `3 saniye` basılı tutmanız yeterlidir.

---

## ⚡ Opsiyonel: Fiziksel Güç Düğmesi (`PWR_SW`) Bağlantısı
- **PC817 Optokuplör:** ESP32 **`GPIO 4`** → `220 Ω` direnç → PC817 Anot (`+`), Katot → **`GND`**. Çıkış bacakları anakartın **`PWR_SW`** soketine paralel bağlanır (`Active-HIGH`).
- **Standart Röle Modülü:** `IN` → **`GPIO 4`**, `COM` + `NO` → **`PWR_SW`** (panelden modüle göre `Active-LOW` veya `Active-HIGH` seçin).
