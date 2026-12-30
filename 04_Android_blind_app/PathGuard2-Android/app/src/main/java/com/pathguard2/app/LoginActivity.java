package com.pathguard2.app;

import android.content.Context;
import android.content.Intent;
import android.os.Bundle;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.speech.tts.TextToSpeech;
import android.text.Editable;
import android.text.TextWatcher;
import android.view.KeyEvent;
import android.view.View;
import android.view.inputmethod.InputMethodManager;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.TextView;
import android.widget.Toast;

import androidx.appcompat.app.AlertDialog;
import androidx.appcompat.app.AppCompatActivity;

import java.util.Locale;

/**
 * 登录页：本地账号（用户名 + 密码），完全离线，无需手机号、短信或第三方平台。
 * 账号凭据由 LocalAccountStore 加盐哈希保存在本机；常去地点与个性化偏好按 userId 隔离。
 * 若输入的用户名尚未注册，则自动创建账号并登录，方便不同使用者快速拥有独立数据。
 *
 * 无障碍：三击音量上键播报登录引导，输入错误与登录结果自动语音播报。
 */
public class LoginActivity extends AppCompatActivity {
    private static final long TRIPLE_TAP_WINDOW_MS = 550L;

    private EditText etUser, etPwd;
    private TextView btnSubmit, btnGuest, tvUserErr, tvPwdErr, btnTerms, btnPrivacy;
    private CheckBox cbAgree;

    private TextToSpeech guideTts;
    private String pendingGuide = "";
    private long[] volumeUpTimes = new long[3];
    private int volumeUpCount = 0;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        getWindow().addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        setContentView(R.layout.activity_login);

        etUser = findViewById(R.id.et_login_user);
        etPwd = findViewById(R.id.et_login_pwd);
        tvUserErr = findViewById(R.id.tv_login_user_err);
        tvPwdErr = findViewById(R.id.tv_login_pwd_err);
        btnSubmit = findViewById(R.id.btn_login_submit);
        btnGuest = findViewById(R.id.btn_login_guest);
        cbAgree = findViewById(R.id.cb_login_agree);
        btnTerms = findViewById(R.id.btn_login_terms);
        btnPrivacy = findViewById(R.id.btn_login_privacy);

        etUser.setContentDescription("账号名输入框，2 到 16 个字符");
        etPwd.setContentDescription("密码输入框，至少 4 位");
        btnSubmit.setContentDescription("登录或注册账号");
        btnGuest.setContentDescription("暂不登录，直接进入软件");
        cbAgree.setContentDescription("我已阅读并同意用户协议和隐私政策");

        etUser.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) { }
            @Override public void onTextChanged(CharSequence s, int start, int before, int count) { }
            @Override public void afterTextChanged(Editable s) { clearError(etUser, tvUserErr); }
        });
        etPwd.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) { }
            @Override public void onTextChanged(CharSequence s, int start, int before, int count) { }
            @Override public void afterTextChanged(Editable s) { clearError(etPwd, tvPwdErr); }
        });

        cbAgree.setOnCheckedChangeListener((buttonView, isChecked) -> {
            if (isChecked) speakGuide("已同意用户协议和隐私政策");
        });
        btnTerms.setOnClickListener(v -> showAgreementDialog(false));
        btnPrivacy.setOnClickListener(v -> showAgreementDialog(true));

        btnSubmit.setOnClickListener(v -> submitLogin());
        btnGuest.setOnClickListener(v -> {
            if (!ensureAgreed()) return;
            UserSession.loginGuest(this);
            goMain("已进入游客模式，可在「我的」页随时登录");
        });
    }

    private void showAgreementDialog(boolean privacy) {
        String title = privacy ? "隐私政策" : "用户协议";
        String body = privacy
                ? "1. 本软件为离线助盲导航工具，你的账号名、昵称、常去地点、个人别称与个性化偏好（含步态统计摘要）以本机保存为主；连接电脑端中控（PathGuard 中转服务）时会通过局域网同步一份到电脑端，用于备份与换机恢复与个性化步态趋势，不上传互联网，不向第三方共享。\n\n"
                  + "2. 密码仅以加盐哈希保存在本机，不会同步到电脑端；请自行保管账号与密码，本机卸载应用后数据无法恢复，建议定期导出备份。\n\n"
                  + "3. 你可以在「我的」页随时导出、清空个人数据或注销账号；注销将删除本机账号、相关数据以及电脑端保存的该账号档案与步态记录。\n\n"
                  + "4. 导航辅助不能替代专业导盲设备，请留意周围环境安全。"
                : "1. 本软件提供室内外导航与语音辅助功能，仅作为出行辅助，不替代专业导盲器具。\n\n"
                  + "2. 不同使用者可使用各自账号登录，常去地点、播报语速与偏好按账号独立保存，互不影响。\n\n"
                  + "3. 请勿依赖单一数据源判断障碍，遇到危险请立即停步并向他人求助。\n\n"
                  + "4. 数据始终以本机保存为主，你可以随时在「我的」页导出备份。";
        new AlertDialog.Builder(this)
                .setTitle(title)
                .setMessage(body)
                .setPositiveButton("同意并勾选", (d, w) -> {
                    cbAgree.setChecked(true);
                    toast("已同意" + title);
                })
                .setNegativeButton("关闭", null)
                .show();
        speakGuide(title);
    }

    private boolean ensureAgreed() {
        if (cbAgree.isChecked()) return true;
        String msg = "请先阅读并同意用户协议和隐私政策";
        toast(msg);
        speakGuide(msg);
        vibrate(40);
        return false;
    }

    private void showError(EditText et, TextView err, String message) {
        err.setText(message);
        err.setVisibility(View.VISIBLE);
        et.setBackgroundResource(R.drawable.bg_login_input_err);
        speakGuide(message);
    }

    private void clearError(EditText et, TextView err) {
        err.setVisibility(View.GONE);
        et.setBackgroundResource(R.drawable.bg_login_input);
    }

    private void submitLogin() {
        if (!ensureAgreed()) return;
        String username = etUser.getText().toString().trim();
        String password = etPwd.getText().toString();

        if (!LocalAccountStore.isValidUsername(username)) {
            showError(etUser, tvUserErr, "账号名需为 2 到 16 个字符，不能含空格");
            return;
        }
        clearError(etUser, tvUserErr);
        if (!LocalAccountStore.isValidPassword(password)) {
            showError(etPwd, tvPwdErr, "密码需为 4 到 32 位");
            return;
        }
        clearError(etPwd, tvPwdErr);

        LocalAccountStore.Account existing = LocalAccountStore.findByUsername(this, username);
        if (existing != null) {
            LocalAccountStore.Account ok = LocalAccountStore.verify(this, username, password);
            if (ok == null) {
                showError(etPwd, tvPwdErr, "密码不正确，请重新输入");
                vibrate(40);
                return;
            }
            UserSession.login(this, ok.userId, ok.nickname, "", UserSession.TYPE_LOCAL);
            goMain("欢迎回来，" + ok.nickname + "，你的常去地点已载入");
            return;
        }

        LocalAccountStore.Account created = LocalAccountStore.register(this, username, password);
        if (created == null) {
            showError(etUser, tvUserErr, "账号创建失败，请换个账号名重试");
            return;
        }
        UserSession.login(this, created.userId, created.nickname, "", UserSession.TYPE_LOCAL);
        goMain("已创建账号「" + created.nickname + "」，常去地点将单独保存");
    }

    private void goMain(String message) {
        hideKeyboard();
        UserSession.User user = UserSession.current(this);
        if (user.isReal()) MemoryStore.mergeGuestInto(this, user.userId);
        toast(message);
        speakGuide("登录成功，正在进入软件");
        startActivity(new Intent(this, MainActivity.class));
        finish();
    }

    private void ensureGuideTts() {
        if (guideTts != null) return;
        try {
            guideTts = new TextToSpeech(this, status -> {
                if (status == TextToSpeech.SUCCESS) {
                    guideTts.setLanguage(Locale.CHINA);
                    guideTts.setSpeechRate(UserPrefs.get(this).ttsRate);
                    if (!pendingGuide.isEmpty()) {
                        String text = pendingGuide;
                        pendingGuide = "";
                        speakGuide(text);
                    }
                }
            });
        } catch (Exception ignored) { }
    }

    private void speakGuide(String text) {
        if (text == null || text.isEmpty()) return;
        if (guideTts == null) {
            pendingGuide = text;
            ensureGuideTts();
            return;
        }
        try {
            guideTts.speak(text, TextToSpeech.QUEUE_FLUSH, null, "login_guide");
        } catch (Exception ignored) { }
    }

    @Override
    public boolean onKeyDown(int keyCode, KeyEvent event) {
        if (keyCode == KeyEvent.KEYCODE_VOLUME_UP && event.getRepeatCount() == 0) {
            long now = System.currentTimeMillis();
            if (volumeUpCount == 0 || now - volumeUpTimes[volumeUpCount - 1] > TRIPLE_TAP_WINDOW_MS) {
                volumeUpCount = 1;
            } else if (volumeUpCount < 3) {
                volumeUpCount++;
            }
            if (volumeUpCount < 3) volumeUpTimes[volumeUpCount - 1] = now;
            if (volumeUpCount >= 3) {
                volumeUpCount = 0;
                ensureGuideTts();
                vibrate(35);
                String state = cbAgree.isChecked() ? "已同意用户协议。" : "尚未勾选同意用户协议。";
                speakGuide("登录页引导。" + state
                        + "输入 2 到 16 个字符的账号名和至少 4 位密码，点击登录 / 注册。"
                        + "新账号会自动创建，不同使用者的常去地点与播报偏好相互独立。"
                        + "也可点击先逛逛，暂不登录。进入软件后，三击音量上键可随时唤醒语音。");
                return false;
            }
        }
        return super.onKeyDown(keyCode, event);
    }

    private void hideKeyboard() {
        View v = getCurrentFocus();
        if (v == null) return;
        InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
        if (imm != null) imm.hideSoftInputFromWindow(v.getWindowToken(), 0);
    }

    private void toast(String text) {
        Toast.makeText(this, text, Toast.LENGTH_SHORT).show();
    }

    private void vibrate(int ms) {
        try {
            Vibrator vibrator = (Vibrator) getSystemService(Context.VIBRATOR_SERVICE);
            if (vibrator != null && vibrator.hasVibrator()) {
                vibrator.vibrate(VibrationEffect.createOneShot(ms, VibrationEffect.DEFAULT_AMPLITUDE));
            }
        } catch (Exception ignored) { }
    }

    @Override
    protected void onDestroy() {
        if (guideTts != null) {
            try {
                guideTts.stop();
                guideTts.shutdown();
            } catch (Exception ignored) { }
            guideTts = null;
        }
        super.onDestroy();
    }
}
