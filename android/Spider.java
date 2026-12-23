// SPDX-License-Identifier: GPL-3.0-only
package com.github.catvod.crawler;

import android.content.Context;
import java.util.HashMap;
import java.util.List;

/** Host ABI derived from the calls in TvEngine and Vod. No provider is bundled. */
public abstract class Spider {
    public void init(Context context) throws Exception {}
    public void init(Context context, String options) throws Exception { init(context); }
    private UnsupportedOperationException missing(String method) {
        return new UnsupportedOperationException(getClass().getName() + " does not implement " + method);
    }
    public String homeContent(boolean filters) throws Exception { throw missing("homeContent"); }
    public String homeVideoContent() throws Exception { throw missing("homeVideoContent"); }
    public String categoryContent(String id, String page, boolean filters, HashMap<String,String> options) throws Exception { throw missing("categoryContent"); }
    public String searchContent(String query, boolean quick) throws Exception { throw missing("searchContent"); }
    public String detailContent(List<String> ids) throws Exception { throw missing("detailContent"); }
    public String searchContent(String query, boolean quick, String page) throws Exception {
        return searchContent(query, quick);
    }
    public String action(String action) throws Exception { return ""; }
    public void destroy() {}
    public String playerContent(String flag, String id, List<String> flags) throws Exception { throw missing("playerContent"); }
}
