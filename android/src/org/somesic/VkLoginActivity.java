package org.somesic;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Bitmap;
import android.os.Bundle;
import android.view.ViewGroup;
import android.webkit.CookieManager;
import android.webkit.WebChromeClient;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.FrameLayout;

public class VkLoginActivity extends Activity
{
    public static final String EXTRA_TOKEN = "token";
    private static final String START_URL = "https://m.vk.ru/audio";
    private static final String TOKEN_JS =
            "(function(){"
            + "try{"
            + "var keys=Object.keys(localStorage||{});"
            + "var best=null; var bestExp=0;"
            + "for(var i=0;i<keys.length;i++){"
            + "var k=keys[i];"
            + "if(k.indexOf(':web_token:login:auth')<0) continue;"
            + "if(k.indexOf('6287487')<0) continue;"
            + "var raw=localStorage.getItem(k);"
            + "if(!raw) continue;"
            + "try{var obj=JSON.parse(raw);"
            + "if(!obj || !obj.access_token) continue;"
            + "if(String(obj.access_token).indexOf('anonym.')===0) continue;"
            + "var exp=Number(obj.expires||0);"
            + "if(!best || exp>=bestExp){best=raw; bestExp=exp;}"
            + "}catch(e){}"
            + "}"
            + "if(!best){"
            + "for(var i=0;i<keys.length;i++){"
            + "var k=keys[i];"
            + "if(k.indexOf(':web_token:login:auth')<0) continue;"
            + "var raw=localStorage.getItem(k);"
            + "if(!raw) continue;"
            + "try{var obj=JSON.parse(raw);"
            + "if(!obj || !obj.access_token) continue;"
            + "if(String(obj.access_token).indexOf('anonym.')===0) continue;"
            + "var exp=Number(obj.expires||0);"
            + "if(!best || exp>=bestExp){best=raw; bestExp=exp;}"
            + "}catch(e){}"
            + "}"
            + "}"
            + "return best;"
            + "}catch(e){return null;}"
            + "})();";

    private WebView webView;
    private boolean finished = false;

    @Override
    protected void onCreate(Bundle savedInstanceState)
    {
        super.onCreate(savedInstanceState);

        FrameLayout root = new FrameLayout(this);
        webView = new WebView(this);
        root.addView(webView, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        setContentView(root);

        WebSettings settings = webView.getSettings();
        settings.setJavaScriptEnabled(true);
        settings.setDomStorageEnabled(true);
        settings.setDatabaseEnabled(true);
        settings.setUserAgentString(settings.getUserAgentString() + " SomeSicVK/1.0");
        settings.setMixedContentMode(WebSettings.MIXED_CONTENT_COMPATIBILITY_MODE);

        CookieManager.getInstance().setAcceptCookie(true);
        CookieManager.getInstance().setAcceptThirdPartyCookies(webView, true);

        webView.setWebChromeClient(new WebChromeClient());
        webView.setWebViewClient(new WebViewClient() {
            @Override
            public void onPageStarted(WebView view, String url, Bitmap favicon)
            {
                tryExtractToken();
            }

            @Override
            public void onPageFinished(WebView view, String url)
            {
                tryExtractToken();
            }
        });

        if (savedInstanceState != null)
            webView.restoreState(savedInstanceState);
        else
            webView.loadUrl(START_URL);
    }

    private void tryExtractToken()
    {
        if (finished || webView == null)
            return;
        webView.evaluateJavascript(TOKEN_JS, value -> {
            if (finished || value == null)
                return;
            String token = unquoteJsString(value);
            if (token == null || token.isEmpty() || "null".equals(token))
                return;
            // Basic sanity check.
            if (token.indexOf("access_token") < 0)
                return;
            finished = true;
            Intent data = new Intent();
            data.putExtra(EXTRA_TOKEN, token);
            setResult(RESULT_OK, data);
            finish();
        });
    }

    private static String unquoteJsString(String value)
    {
        if (value == null)
            return null;
        String v = value.trim();
        if (v.length() >= 2 && v.charAt(0) == '"' && v.charAt(v.length() - 1) == '"') {
            v = v.substring(1, v.length() - 1);
            v = v.replace("\\\\", "\\")
                 .replace("\\\"", "\"")
                 .replace("\\n", "\n")
                 .replace("\\r", "\r")
                 .replace("\\t", "\t");
        }
        return v;
    }

    @Override
    public void onBackPressed()
    {
        if (webView != null && webView.canGoBack()) {
            webView.goBack();
            return;
        }
        super.onBackPressed();
    }

    @Override
    protected void onDestroy()
    {
        if (webView != null) {
            webView.stopLoading();
            webView.destroy();
            webView = null;
        }
        super.onDestroy();
    }
}
