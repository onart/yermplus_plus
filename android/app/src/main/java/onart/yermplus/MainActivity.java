package onart.yermplus;

import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.provider.MediaStore;
import android.provider.OpenableColumns;
import android.view.View;
import android.webkit.MimeTypeMap;

import androidx.core.view.WindowInsetsCompat;

import com.google.androidgamesdk.GameActivity;
import com.google.androidgamesdk.gametextinput.State;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;

/// 네이티브 라이브러리는 GameActivity가 매니페스트의 android.app.lib_name을 보고 직접 로드합니다.
///
/// 시스템 파일 고르기 다리(Window::requestOpenFile·requestSaveFile, src/platform/yr_gui_mobile.cpp):
/// 네이티브(android_main 스레드)가 yrRequest* 로 시작하고, pollEvents 마다 yrFileState 로 끝났는지 본 뒤 결과를 꺼내고 yrFileReset 합니다.
/// 고르기는 UI 스레드, 파일 읽기·쓰기는 일꾼 스레드에서 합니다. 한 번에 하나만(네이티브가 차례로 넘김).
public class MainActivity extends GameActivity {
    private static final int YR_REQUEST_OPEN = 0x5901;
    private static final int YR_REQUEST_SAVE = 0x5902;
    /// 열기 파일 크기 상한(바이트).
    private static final long YR_OPEN_LIMIT = 1L << 30;

    private final Object yrFileLock = new Object();
    /// 0 없음, 1 고르는 중, 2 끝(네이티브가 꺼내 가기를 기다림).
    private int yrFileState;
    private boolean yrFileOk;
    private byte[] yrFileData;
    private String yrFileName = "";
    /// 저장할 바이트(고르기가 끝날 때까지 들고 있음).
    private byte[] yrSaveData;

    // 파괴된 뒤의 부름을 막음(앱 요청 E38). GameActivity 3.0.5 는 onDestroy 에서 네이티브 객체를 지우고도 그 주소를 그대로 쥡니다. 창은 그 뒤에
    // 떼어지고, 그때 소프트 키보드의 입력 연결이 닫히며(closeConnection → finishComposingText) stateChanged 를 불러 지운 객체를 건드립니다.
    // 창·표면 쪽 콜백은 GameActivity 가 mDestroyed 를 보지만 아래 넷은 안 봅니다. 라이브러리를 올리면 아직 필요한지 다시 보십시오.
    @Override
    public void stateChanged(State newState, boolean dismissed) {
        if (!mDestroyed) super.stateChanged(newState, dismissed);
    }

    @Override
    public void onEditorAction(int action) {
        if (!mDestroyed) super.onEditorAction(action);
    }

    @Override
    public void onSoftwareKeyboardVisibilityChanged(boolean visible) {
        if (!mDestroyed) super.onSoftwareKeyboardVisibilityChanged(visible);
    }

    @Override
    public WindowInsetsCompat onApplyWindowInsets(View v, WindowInsetsCompat insets) {
        return mDestroyed ? insets : super.onApplyWindowInsets(v, insets);
    }

    /// 네이티브 대기 루프(spec-49 EL)를 깨움 — 고르기가 끝나 다음 pollEvents 가 결과를 꺼내 가게(src/platform/yr_gui_mobile.cpp).
    private static native void yrWake();

    /// 시험용(spec-49 EL4, tests/gpu/block_waitloop.cpp): 키 하나를 눌렀다 뗀 것을 UI 스레드에서 이 액티비티에 보냅니다 — 실제 키와 같은
    /// dispatchKeyEvent → GameActivity → 글루 길(커널·InputDispatcher 만 건너뜀). 자기 창 주입(Instrumentation)은 INJECT_EVENTS 권한이 있어야 해서.
    public void yrTestKey(final int keyCode) {
        runOnUiThread(() -> {
            final long t = android.os.SystemClock.uptimeMillis();
            dispatchKeyEvent(new android.view.KeyEvent(t, t, android.view.KeyEvent.ACTION_DOWN, keyCode, 0));
            dispatchKeyEvent(new android.view.KeyEvent(t, t, android.view.KeyEvent.ACTION_UP, keyCode, 0));
        });
    }

    /// extensions: ';' 로 가른 확장자(점 없이). 이미 고르는 중이면 false.
    public boolean yrRequestOpenFile(String extensions) {
        synchronized (yrFileLock) {
            if (yrFileState == 1) return false;
            yrFileState = 1;
            yrFileOk = false;
            yrFileData = null;
            yrFileName = "";
            yrSaveData = null;
        }
        final ArrayList<String> mimes = new ArrayList<>();
        final MimeTypeMap map = MimeTypeMap.getSingleton();
        boolean allImages = true;
        for (String ext : extensions.split(";")) {
            final String e = ext.trim().toLowerCase();
            if (e.isEmpty()) continue;
            final String mime = map.getMimeTypeFromExtension(e);
            if (mime == null) continue;
            if (!mime.startsWith("image/")) allImages = false;
            if (!mimes.contains(mime)) mimes.add(mime);
        }
        // 이미지만 고르면 Android 13+ 시스템 사진 선택기(갤러리처럼 격자·앨범, 권한 없음 — 사용자 2026-12-05 「일반 파일 탐색은 사진 모아 보기가 까다로움」).
        // 선택기는 MIME 하나만 받으니 여럿이면 image/* (디코드 못 하는 꼴은 네이티브가 거름). 그 밖은 문서 고르기.
        final Intent intent;
        if (allImages && !mimes.isEmpty() && Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            intent = new Intent(MediaStore.ACTION_PICK_IMAGES);
            intent.setType(mimes.size() == 1 ? mimes.get(0) : "image/*");
        } else {
            intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            intent.addCategory(Intent.CATEGORY_OPENABLE);
            intent.setType("*/*");
            if (!mimes.isEmpty()) intent.putExtra(Intent.EXTRA_MIME_TYPES, mimes.toArray(new String[0]));
        }
        yrStart(intent, YR_REQUEST_OPEN);
        return true;
    }

    /// name: 처음 보이는 파일 이름, mime: 문서 꼴. 이미 고르는 중이면 false.
    public boolean yrRequestSaveFile(String name, String mime, byte[] data) {
        synchronized (yrFileLock) {
            if (yrFileState == 1) return false;
            yrFileState = 1;
            yrFileOk = false;
            yrFileData = null;
            yrFileName = "";
            yrSaveData = data;
        }
        final Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType(mime);
        intent.putExtra(Intent.EXTRA_TITLE, name);
        yrStart(intent, YR_REQUEST_SAVE);
        return true;
    }

    public int yrFileState() {
        synchronized (yrFileLock) { return yrFileState; }
    }

    public boolean yrFileOk() {
        synchronized (yrFileLock) { return yrFileOk; }
    }

    public byte[] yrFileData() {
        synchronized (yrFileLock) { return yrFileData; }
    }

    public String yrFileName() {
        synchronized (yrFileLock) { return yrFileName; }
    }

    public void yrFileReset() {
        synchronized (yrFileLock) {
            if (yrFileState != 2) return;
            yrFileState = 0;
            yrFileData = null;
            yrFileName = "";
        }
    }

    private void yrStart(final Intent intent, final int code) {
        runOnUiThread(() -> {
            try {
                startActivityForResult(intent, code);
            } catch (Exception e) {
                // 문서 고르기가 없는 기기 등
                yrFinish(false, null, "");
            }
        });
    }

    private void yrFinish(boolean ok, byte[] data, String name) {
        synchronized (yrFileLock) {
            yrFileOk = ok;
            yrFileData = data;
            yrFileName = name == null ? "" : name;
            yrSaveData = null;
            yrFileState = 2;
        }
        yrWake();
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        if (requestCode != YR_REQUEST_OPEN && requestCode != YR_REQUEST_SAVE) {
            super.onActivityResult(requestCode, resultCode, data);
            return;
        }
        final Uri uri = resultCode == RESULT_OK && data != null ? data.getData() : null;
        if (uri == null) {
            yrFinish(false, null, "");
            return;
        }
        final boolean save = requestCode == YR_REQUEST_SAVE;
        final byte[] toSave;
        synchronized (yrFileLock) { toSave = yrSaveData; }
        new Thread(() -> {
            if (save) {
                boolean ok = false;
                try (OutputStream out = getContentResolver().openOutputStream(uri, "wt")) {
                    if (out != null) {
                        if (toSave != null) out.write(toSave);
                        ok = true;
                    }
                } catch (Exception e) {
                    ok = false;
                }
                yrFinish(ok, null, "");
                return;
            }
            String name = "";
            try (Cursor c = getContentResolver().query(uri, new String[] { OpenableColumns.DISPLAY_NAME }, null, null, null)) {
                if (c != null && c.moveToFirst() && !c.isNull(0)) name = c.getString(0);
            } catch (Exception e) {
                name = "";
            }
            try (InputStream in = getContentResolver().openInputStream(uri)) {
                if (in == null) {
                    yrFinish(false, null, "");
                    return;
                }
                final ByteArrayOutputStream buf = new ByteArrayOutputStream();
                final byte[] chunk = new byte[1 << 16];
                long total = 0;
                int n;
                while ((n = in.read(chunk)) > 0) {
                    total += n;
                    if (total > YR_OPEN_LIMIT) {
                        yrFinish(false, null, "");
                        return;
                    }
                    buf.write(chunk, 0, n);
                }
                yrFinish(true, buf.toByteArray(), name);
            } catch (Exception e) {
                yrFinish(false, null, "");
            }
        }, "yr-file").start();
    }
}
