# ChihanaGBK v2.4.5.0

Kaguya 引擎用 x86 `version.dll` 代理 DLL：在「轉簡中」(Locale Emulator) 啟動下，讓遊戲正確顯示 GBK 文字。所有修補都在記憶體中進行，**原版 exe 不會被修改**。

固定使用 CP936（GBK）。**不支援 Big5（950）**，原因與正體中文的建議做法見下方〈為什麼只支援 GBK〉。

## 安裝

1. 將 `version.dll` 與 `ChihanaGBK.ini` 放在遊戲 exe（例如 `Start.exe`）同一個資料夾。
2. （選用）把要使用的 `.ttf`／`.ttc`／`.otf` 放在**同一個資料夾**（與 `version.dll` 並排），不必安裝到系統，也不必設定字型名稱；沒放字型檔就使用 ini 的系統字型（見〈本地字型〉）。
3. 用「轉簡中」啟動遊戲。
4. 遊戲 exe 必須匯入 `VERSION.dll`。資料夾裡若已有別的 `version.dll` 會被取代。

最低系統需求：Windows Vista 以上（使用 `FlsAlloc`、`InitOnceExecuteOnce`）。

## v2.4.5.0 變更

- **自動補 CP936 旗標**：只宣告 Big5 等字集的本地字型，Windows 在 `Charset=134` 下會換成別的字型。現在啟動時會在記憶體中補上旗標（原字型檔不變）。`[Font] CharsetFix=0` 可關閉。
- 只處理資料夾內「被採用」的字型；`Face` 指定的系統字型不處理。OS/2 版本 0 的舊字型無法補，只寫警告。
- 旗標不會增加字形：字型裡沒有的字仍由系統替代或顯示空白。

## v2.4.4.0 變更

- **本地字型改為「`version.dll` 同資料夾」並自動採用**：不再需要 `fonts` 子資料夾。字型檔放在 `version.dll` 旁邊即可，載入後會讀出字型檔內的**家族名稱**自動當作字型，不必再讓 `Face` 與字型檔名稱相符。
- **沒有字型檔才用系統字型**：資料夾內沒有字型檔、或讀取／載入失敗時，退回 `[Font] Face` 指定的系統字型。
- 新增 `FontFile`（資料夾內有多個字型檔時指定要採用哪一個）與 `LocalFont`（`0` = 停用本地字型）；`FontDir` 預設改為空（= DLL 所在資料夾），仍可指定子資料夾或絕對路徑。
- 字型名稱解析器不信任檔案內容：所有位移與長度都經過檢查，名稱含控制字元（含 NUL）一律拒絕。

## v2.4.3.0 變更

- **私有字型載入**：新增 `[Font] FontDir`（預設 `fonts`）。啟動時把資料夾內的 `.ttf`／`.ttc`／`.otf` 以 `FR_PRIVATE` 載入，字型不必安裝到系統。
- **原版 version.dll 載入失敗不再靜默**：記錄失敗階段與錯誤碼寫入 Log（不受 `Debug` 影響），預設再跳出一次警告訊息（`[Options] ShowErrors=0` 可關閉）。原版缺少匯出函式時，對應的匯出函式回傳 `FALSE`／`0` 並設定 `ERROR_PROC_NOT_FOUND`。
- 新增 `ShowErrors` 設定；`ChihanaGBK.ini` 與資源說明同步更新。

## v2.4.2.2 變更

- **條件式 +1 修正加上三道防護**（見〈WCTMB 容量差 1 byte 的修正〉）：Query／Convert 兩個呼叫位置都必須在主 EXE 映像內；目的緩衝區的 need 位元組必須是可寫入的已提交記憶體；need 不得超過 64 KB。
- **`[Font] Charset` 驗證**：只接受 `134`、`1`、`0`（自動，等同 134）。其他值會寫入警告並改用 134。
- **警告一律寫入 Log**：設定錯誤（Charset 不相容、HeightScale 超出範圍）不受 `Debug` 設定影響。
- 以具名常數取代 932／936／134 字面值；消除 `-Wall -Wextra` 的 3 個轉型警告（目前 0 警告）。
- 版本字串、說明文件與資源說明全部同步為 2.4.2.2。

## 編碼行為

- `ReaderWrap` 範圍內的五個 params 欄位使用 CP936（GBK）：`GameTitle`、`DisplayTitle`、`Brand`、`DefaultFirst`、`DefaultSecond`。
- `ReaderWrap` 範圍外的一般文字（含資源名）維持 CP932，與封包內的 Shift-JIS 名稱一致。
- `params.dat` 保持原始資料；DLL 僅在執行時轉換上述五個欄位。
- `message.dat` 的匯入與回存編碼由 Kaguya_YaneKit 工具負責；DLL 不直接重新編碼該檔案。
- `】`、`【`、全形空白（Shift-JIS `81 40`，在 GBK 下會顯示成 `丂`）與半形加全形空白，載入時改為 GBK 位元組。
- params 讀取點與標點字串位址由 `kaguya_scan.h` 在載入時自動掃描；掃不到只略過這部分，字型與編碼規則照常運作。

## 為什麼只支援 GBK

曾嘗試 Big5（CodePage 950、字元集 136），結果日文資源名變成問號、遊戲無法讀取素材。原因不在 DLL 的轉換，而在 **exe 本身有不少轉換直接使用系統碼頁**（`MultiByteToWideChar` 的 CodePage 為 `3`、`0` 或變數，以及 CRT 轉換），而本 DLL 只攔截 `WideCharToMultiByte`。

遊戲內的日文資源名是 Shift-JIS 位元組。以 exe 內的實際路徑字串做「用系統碼頁解碼再編碼」的來回測試：

| 系統碼頁 | A000（800 條路徑） | h000（1046 條路徑） |
|---|---|---|
| 932（日文原版） | 0 條損壞 | 0 條損壞 |
| **936（轉簡中）** | **0 條損壞** | **4 條損壞** |
| **950（轉繁中）** | **799 條損壞** | **1045 條損壞** |

- GBK 接受幾乎所有 Shift-JIS 位元組組合，解碼後再編碼會把原位元組還回去，名稱不會被破壞。
- Big5 接受的位元組組合少很多，Shift-JIS 位元組在 Big5 下會被判為無效而變成 `?`，來回後名稱損壞。
- Big5 本身也缺字：長音符 `ー`（U+30FC）不在 Big5 內（GBK 有，`A960`）；6356 個 JIS 漢字中有 1030 個（約 16%）Big5 無法編碼，GBK 為 100%。

注意：以上是以資料與呼叫點做的分析與模擬，並非逐一追蹤出 Big5 測試中具體是哪一個轉換造成損壞。若要確認，可用 `Debug=2` 在實機上檢查 CodePage 為 `0` 或 `950` 且輸出含 `3F` 的紀錄。

### 正體中文怎麼用

**用 GBK 編碼存放正體字，搭配正體字型即可。**

- GBK 涵蓋 Big5 的全部 13,070 個漢字（實測涵蓋率 100%），不會缺字。
- 編碼只決定位元組如何存放，字形由**字型**決定。`Face=LXGW Wenkai TC Medium` 之類的正體字型會顯示正體字形。
- 啟動方式維持「轉簡中」，`Charset` 維持 `134`。
- **不要把 `Charset` 改成 136**：GDI 會依字型字集解碼 ANSI 文字，GBK 位元組被當成 Big5 解讀會整片亂碼。

## INI 設定

`ChihanaGBK.ini` 與遊戲 exe、`version.dll` 放在同一資料夾。

```ini
[Options]
EncodingEnabled=1
ShowErrors=1
Debug=0

[Font]
Face=LXGW Wenkai TC Medium
LocalFont=1
FontDir=
FontFile=
Charset=134
Weight=0
HeightScale=100

[Params]
ExtraSites=
```

### EncodingEnabled

- `1`：啟用 CP932／CP936 文字處理、五個 params `ReaderWrap`、`ExtraSites` 與 GBK 位元組修補。
- `0`：停用文字轉碼、params 掃描、`ReaderWrap`、`ExtraSites` 與文字位元組修補，但仍保留字型名稱修改（此時保留遊戲原始 `lfCharSet`）。

### Debug

- `0`：不寫 Log（設定錯誤的警告除外，一律寫入）。
- `1`：基本初始化與 Hook Log，含掃描結果與修補處數。
- `2`：另外記錄 WCTMB 轉碼前後位元組與視窗標題位元組。

### Charset

`Charset` 是 Windows `LOGFONT.lfCharSet` 字型字集，**必須與文字位元組的實際編碼一致**。本 DLL 的文字固定為 GBK，所以：

| 值 | 說明 |
|---|---|
| `134` | GB2312_CHARSET，預設，正確值 |
| `1` | DEFAULT_CHARSET，由系統碼頁 936 決定；指定的字型找不到對應字集時可試 |
| `0` | 自動，等同 134 |
| 其他（`136`、`128`…） | 與 GBK 不相容；載入時寫入警告並改用 134 |

`EncodingEnabled=0` 時不套用也不驗證此值。

### ShowErrors

- `1`（預設）：載入 Windows 系統的原版 `version.dll` 失敗時，跳出一次警告訊息。
- `0`：只寫入 Log。無論設定為何，錯誤都會寫入 `ChihanaGBK.log`。

### Face、FontDir、Weight、HeightScale

- `Face`：**系統字型**的家族名稱（不是檔名），在沒有本地字型時使用；必須是已安裝在系統的字型；留空代表不替換字型名稱。
- `LocalFont`、`FontDir`、`FontFile`：本地字型設定，見〈本地字型〉。
- `Weight`：`lfWeight` 小於 400 的字型改成此值（遊戲預設 300）；`0` 不改，粗體不受影響。
- `HeightScale`：字高縮放百分比，有效範圍 10..1000，超出會寫入警告並改用 100。文字框排版由遊戲計算，放太大可能超出文字框。

### ExtraSites

額外要改用 CP936 轉碼的 params 欄位讀取點位址，逗號分隔（例如 `0x42CA25,0x42CB10`）。只有掃描成功時有效；每個位址都會先驗證確實是對 reader 的 `call` 才會修補。

## 本地字型

字型檔放在 **`version.dll` 旁邊**，DLL 會自動載入並採用；沒有字型檔才使用 ini 的系統字型。

### 取用順序

1. `version.dll` 所在資料夾（或 `FontDir` 指定的資料夾）內的 `.ttf`／`.ttc`／`.otf`：以 `AddFontResourceExW(..., FR_PRIVATE, ...)` 載入，並讀出字型檔內的家族名稱，自動作為字型。
2. 沒有字型檔、或讀取／載入失敗：維持 `[Font] Face` 指定的系統字型。

### 設定

| 設定 | 說明 |
|---|---|
| `LocalFont` | `1`（預設）啟用；`0` 不載入、不採用資料夾內的字型，一律用 `Face` |
| `FontDir` | 留空 = `version.dll` 所在資料夾（預設）；填子資料夾（例如 `fonts`）= 以 DLL 資料夾為基準的相對路徑；也可填絕對路徑或網路路徑 |
| `FontFile` | 資料夾內有多個字型檔時，指定要採用的檔名（不分大小寫）；留空 = 取檔名排序第一個 |

### 行為與限制

- 字型只對這個遊戲程序有效，程序結束即釋放，不會改動系統；不受 `EncodingEnabled` 影響。
- 資料夾內**所有**字型檔都會被載入（最多 512 個，不含子資料夾），但只**採用**一個（`FontFile` 指定的，或檔名排序第一個）。
- 採用的是字型檔 `name` 表的家族名稱（`nameID 1`，也是 GDI 使用的名稱；優先 Windows 英文名稱）。`.ttc` 取第一個字型。家族名稱超過 31 個字元，或含有目前系統碼頁無法表示的字元時，無法採用，會寫入警告並改用 `Face`。
- `FontFile` 指定的檔案不存在或載入失敗時，**不會**偷偷改用別的字型檔，而是寫入警告並改用 `Face`。
- 資料夾不存在或沒有字型檔時直接略過（`Debug=1` 時會寫入 Log）；找到字型檔但全部載入失敗，會寫入警告。
- 載入發生在 DLL 初始化時（第一次呼叫版本查詢函式時）。若遊戲在那之前就建立了字型，這些字型不會用到本地字型；可用 `Debug=1` 檢查 Log 的順序。
- 注意：遊戲資料夾裡若剛好有別的字型檔（例如遊戲自己附的），預設會取檔名排序第一個。想避免請設定 `FontFile`，或把 `LocalFont` 設成 `0`。
- 字型檔的授權由使用者自行確認。

## 錯誤回報

DLL 啟動時要先載入 Windows 系統目錄的原版 `version.dll`，再轉接遊戲的版本查詢呼叫。若載入失敗：

| 階段 | 情況 |
|---|---|
| 取不到系統目錄 | 無法組出原版 DLL 路徑 |
| 載入失敗 | `LoadLibraryA` 失敗，Log 會記錄路徑與錯誤碼 |
| 缺少匯出函式 | 原版缺少 `GetFileVersionInfoA`、`GetFileVersionInfoSizeA`、`VerQueryValueA` 其中之一 |

處理方式：

- 一律寫入 `ChihanaGBK.log`（不受 `Debug` 影響）。
- `ShowErrors=1` 時跳出**一次**警告訊息（不在初始化回呼內顯示，避免訊息迴圈重入）。
- 對應的匯出函式回傳 `FALSE`／`0` 並設定 `ERROR_PROC_NOT_FOUND`，而不是靜默失敗。

## WCTMB 容量差 1 byte 的修正

遊戲的 ATL 風格轉換會先以 `cbMultiByte=0` 查詢需求長度，再用 `cchWideChar=-1`（含結尾 NUL）、但 `cbMultiByte` 只給「需求 − 1」的容量做實際轉換，轉換後自己補 NUL。容量差 1 byte 時 API 回傳 0（`ERROR_INSUFFICIENT_BUFFER`）。

本版在符合**全部**以下條件時，才把實際轉換的容量放大為查詢所得的需求長度：

1. 位於 `ReaderWrap` 範圍內。
2. Query／Convert 已配對（同一執行緒、來源指標及所有轉換參數相同）。
3. CP936、`cchWideChar = -1`。
4. 需求長度恰好比 `sl` 多 1 byte。
5. Query 與 Convert 兩個呼叫位置都在主 EXE 映像內。
6. 目的緩衝區的需求長度範圍是可寫入的已提交記憶體（`VirtualQuery` 檢查）。
7. 需求長度不超過 64 KB。

只有符合條件的呼叫使用放大後的容量，其餘 WCTMB 呼叫維持原始參數。放大後多寫入的 1 byte 就是遊戲隨後要補的 NUL，位於 ATL `CString` 本來就預留的結尾位置。

## WCTMB 診斷（Debug=2）

每筆診斷會記錄：

- `caller`：呼叫返回位址。
- `rva`：相對於主 EXE 的 RVA；`FFFFFFFF` 代表呼叫位置不在主 EXE 映像內。
- `kind`：`QUERY`（需求長度查詢）或 `CONVERT`（實際輸出轉換）。
- `paired`、`query_rva`、`need`：是否與查詢配對、配對到的查詢位置、查詢得到的需求容量。
- `sl`、`gap`：遊戲提供的目的緩衝區容量；`gap = need - sl`，正數代表容量不足。
- `dst_req`、`pre_*`、`post_*`、`changed`：目的緩衝區前後快照（最多 96 bytes，不超過遊戲傳入的 `sl`，用 `ReadProcessMemory` 讀取，不可讀時記錄 `<unreadable>`），及前後內容不同的 byte 數；`-1` 代表無法比較。

快照只在 `Debug=2`、`ReaderWrap` 範圍內且目的指標與容量有效時擷取，不寫入緩衝區，也不單獨證明轉換結果有效。

## 既有功能

本地字型（同資料夾自動採用）、原版 version.dll 載入失敗回報、UTF-8 Debug Log（含 PID／TID）、`LastError` 保護、IAT Hook、FLS 每執行緒狀態、`ReaderWrap`（堆疊在 stdcall 與 cdecl 兩種情況下皆平衡）、五個 params 欄位掃描、`ExtraSites`、GBK 標點與空白修補、字型 Hook（含 `Lib\Graphics.dll` 等動態載入模組）、`InitOnce` 延後初始化、三個 ANSI 版本 API 匯出。

`kaguya_scan.h` 本次未修改。

## 建置與測試

目標為 Windows x86 Release。使用 GitHub Actions 手動 `workflow_dispatch` 建置；或在本機以 32 位元 MinGW：

```
i686-w64-mingw32-windres -c 65001 -O coff -i chihana_gbk.rc -o chihana_gbk_res.o
i686-w64-mingw32-gcc -O2 -Wall -Wextra -s -shared -o version.dll chihana_gbk.c chihana_gbk_res.o -Wl,--kill-at -static-libgcc -lkernel32
```

預期 `-Wall -Wextra` 零警告。建置後請在目標遊戲以 `Debug=2` 實測並檢查 `ChihanaGBK.log`。

## 倉庫整理

- 預先編譯的 `version.dll`、`*.zip` 不放進原始碼資料夾，請發佈在 GitHub Releases（已加入 `.gitignore`）。
- 舊的 `claudeAI_ChihanaGBK_v2.4.zip` 是舊版內含二進位檔，請從倉庫刪除。
