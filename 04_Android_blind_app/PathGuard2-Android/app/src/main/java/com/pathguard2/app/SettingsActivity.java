package com.pathguard2.app;

import android.content.Context;
import android.os.Bundle;
import android.widget.CompoundButton;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;

import androidx.appcompat.app.AppCompatActivity;

/**
 * 个性化偏好设置：语速、播报详略、默认场景、欢迎语与自动记忆，按账号隔离持久化。
 */
public class SettingsActivity extends AppCompatActivity {
    private UserPrefs prefs;
    private TextView[] rateBtns, verbBtns, sceneBtns;
    private Switch swWelcome, swAutoRemember;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_settings);
        prefs = UserPrefs.get(this);

        rateBtns = new TextView[]{
                findViewById(R.id.btn_rate_slow),
                findViewById(R.id.btn_rate_normal),
                findViewById(R.id.btn_rate_fast)
        };
        verbBtns = new TextView[]{
                findViewById(R.id.btn_verb_brief),
                findViewById(R.id.btn_verb_standard),
                findViewById(R.id.btn_verb_detailed)
        };
        sceneBtns = new TextView[]{
                findViewById(R.id.btn_scene_indoor),
                findViewById(R.id.btn_scene_outdoor)
        };
        swWelcome = findViewById(R.id.sw_welcome);
        swAutoRemember = findViewById(R.id.sw_auto_remember);

        rateBtns[0].setOnClickListener(v -> setRate(0.8f));
        rateBtns[1].setOnClickListener(v -> setRate(1.0f));
        rateBtns[2].setOnClickListener(v -> setRate(1.2f));

        verbBtns[0].setOnClickListener(v -> setVerbosity(UserPrefs.VERBOSITY_BRIEF));
        verbBtns[1].setOnClickListener(v -> setVerbosity(UserPrefs.VERBOSITY_STANDARD));
        verbBtns[2].setOnClickListener(v -> setVerbosity(UserPrefs.VERBOSITY_DETAILED));

        sceneBtns[0].setOnClickListener(v -> setDefaultOutdoor(false));
        sceneBtns[1].setOnClickListener(v -> setDefaultOutdoor(true));

        swWelcome.setOnCheckedChangeListener((buttonView, isChecked) -> {
            prefs.welcomeEnabled = isChecked;
            prefs.save();
        });
        swAutoRemember.setOnCheckedChangeListener((buttonView, isChecked) -> {
            prefs.autoRemember = isChecked;
            prefs.save();
        });

        findViewById(R.id.btn_settings_back).setOnClickListener(v -> finish());
        render();
    }

    private void setRate(float rate) {
        prefs.ttsRate = rate;
        prefs.save();
        render();
        toast("播报语速已调整，下次播报生效");
    }

    private void setVerbosity(int verbosity) {
        prefs.verbosity = verbosity;
        prefs.save();
        render();
        toast("播报详略已调整");
    }

    private void setDefaultOutdoor(boolean outdoor) {
        prefs.defaultOutdoor = outdoor;
        prefs.save();
        render();
        toast(outdoor ? "下次启动默认进入室外高德模式" : "下次启动默认进入室内导航模式");
    }

    private void render() {
        highlight(rateBtns, prefs.ttsRate <= 0.85f ? 0 : (prefs.ttsRate >= 1.15f ? 2 : 1));
        highlight(verbBtns, prefs.verbosity);
        highlight(sceneBtns, prefs.defaultOutdoor ? 1 : 0);
        swWelcome.setChecked(prefs.welcomeEnabled);
        swAutoRemember.setChecked(prefs.autoRemember);
    }

    private void highlight(TextView[] group, int selected) {
        for (int i = 0; i < group.length; i++) {
            boolean on = i == selected;
            group[i].setBackgroundResource(on ? R.drawable.bg_nav_active : R.drawable.bg_secondary);
            group[i].setTextColor(getResources().getColor(on ? R.color.primary : R.color.text_secondary));
            group[i].setTypeface(android.graphics.Typeface.defaultFromStyle(
                    on ? android.graphics.Typeface.BOLD : android.graphics.Typeface.NORMAL));
        }
    }

    private void toast(String text) {
        Toast.makeText(this, text, Toast.LENGTH_SHORT).show();
    }

    @Override
    protected void onResume() {
        super.onResume();
        prefs = UserPrefs.get(this);
        render();
    }

    @Override
    public void onBackPressed() {
        finish();
    }
}
