package com.dmcrengine.nativeviewer;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.BitmapDrawable;
import android.graphics.drawable.Drawable;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.BaseAdapter;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.TextView;

/**
 * The files of the opened archive in a panel that slides in from the left
 * (the ☰ button). Closed until asked for; a tap beside it closes it. It owns
 * no session: names and previews come from the core.
 */
public final class FilesDrawer extends FrameLayout {
    public interface Listener {
        void onFile(int index, String title);
        /** The archive's own scene, from its title row. */
        void onArchive();
        void onFullScreen();
        void onOpenFile();
        void onLibrary();
    }

    private static final int SLIDE_MS = 160;

    private final View shade;
    private final LinearLayout panel;
    private final TextView archiveView;
    private final TextView emptyView;
    private final View fullScreenButton;
    private final ListView list;
    private final Files files = new Files();
    private final Listener listener;
    private long session;
    private int selected = -1;
    private boolean open;

    public FilesDrawer(Context context, Listener listener) {
        super(context);
        this.listener = listener;
        setVisibility(GONE);

        shade = new View(context);
        shade.setBackgroundColor(0x99000000);
        shade.setContentDescription("Close the files panel");
        shade.setOnClickListener(v -> close());
        addView(shade, new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));

        panel = new LinearLayout(context);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setBackgroundColor(0xff16161c);
        panel.setClickable(true);  // taps between the rows stay here
        addView(panel, new LayoutParams(dp(300), LayoutParams.MATCH_PARENT, Gravity.START));

        archiveView = row("", 15f);
        archiveView.setTypeface(Typeface.DEFAULT_BOLD);
        archiveView.setOnClickListener(v -> listener.onArchive());
        panel.addView(archiveView);

        final LinearLayout modes = new LinearLayout(context);
        modes.setOrientation(LinearLayout.HORIZONTAL);
        modes.setPadding(dp(12), 0, dp(12), dp(8));
        modes.addView(modeChip(context, "☰  Panel", true, null));
        fullScreenButton = modeChip(context, "▦  Full screen", false, v -> listener.onFullScreen());
        modes.addView(fullScreenButton);
        panel.addView(modes);

        emptyView = row("This file has no other files inside.", 14f);
        emptyView.setTextColor(0xff9aa0ae);
        panel.addView(emptyView);

        list = new ListView(context);
        list.setDivider(null);
        list.setAdapter(files);
        list.setOnItemClickListener((parent, view, index, id) -> listener.onFile(index, title(index)));
        panel.addView(list, new LinearLayout.LayoutParams(LayoutParams.MATCH_PARENT, 0, 1f));

        final TextView library = row("📚  Game library", 14f);
        library.setOnClickListener(v -> listener.onLibrary());
        panel.addView(library);
        final TextView openFile = row("📂  Open a file…", 14f);
        openFile.setOnClickListener(v -> listener.onOpenFile());
        panel.addView(openFile);
    }

    /** One of the two ways to see the files; the one shown is lit and does nothing. */
    static TextView modeChip(Context context, String text, boolean on, OnClickListener pick) {
        final float density = context.getResources().getDisplayMetrics().density;
        final TextView chip = new TextView(context);
        chip.setText(text);
        chip.setTextSize(13f);
        chip.setTextColor(on ? Color.WHITE : 0xffb8bdc9);
        chip.setBackgroundColor(on ? 0xff3a5a8c : 0xff2a2a33);
        chip.setGravity(Gravity.CENTER);
        chip.setMinHeight(Math.round(40 * density));
        chip.setPadding(Math.round(12 * density), 0, Math.round(12 * density), 0);
        chip.setSelected(on);
        chip.setContentDescription(text.substring(1).trim() + (on ? ", shown now" : ""));
        if (pick != null) chip.setOnClickListener(pick);
        return chip;
    }

    public boolean isOpen() { return open; }

    /** `owner`: the archive whose files are listed, 0 for none; `chosen`: the file on the view, -1 none. */
    public void open(long owner, String archive, int chosen, boolean fullScreenToo) {
        session = owner;
        selected = chosen;
        archiveView.setText(archive);
        archiveView.setVisibility(owner != 0 ? VISIBLE : GONE);
        final boolean any = files.getCount() > 0;
        emptyView.setVisibility(any ? GONE : VISIBLE);
        fullScreenButton.setVisibility(any && fullScreenToo ? VISIBLE : GONE);
        files.notifyDataSetChanged();
        list.setSelection(Math.max(0, chosen - 2));

        final int room = ((View) getParent()).getWidth();
        final int width = room > 0 ? Math.min(dp(340), Math.round(room * 0.86f)) : dp(300);
        panel.getLayoutParams().width = width;
        panel.requestLayout();
        open = true;
        setVisibility(VISIBLE);
        panel.animate().cancel();
        shade.animate().cancel();
        panel.setTranslationX(-width);
        shade.setAlpha(0f);
        panel.animate().translationX(0f).setDuration(SLIDE_MS).withEndAction(null).start();
        shade.animate().alpha(1f).setDuration(SLIDE_MS).start();
    }

    public void close() {
        if (!open) return;
        open = false;
        shade.animate().alpha(0f).setDuration(SLIDE_MS).start();
        panel.animate().translationX(-panel.getWidth()).setDuration(SLIDE_MS).withEndAction(() -> {
            if (!open) {
                setVisibility(GONE);
                release();
            }
        }).start();
    }

    /** At once and without a session: the archive is about to be closed. */
    public void drop() {
        open = false;
        panel.animate().cancel();
        shade.animate().cancel();
        setVisibility(GONE);
        release();
    }

    private void release() {
        session = 0;
        files.notifyDataSetChanged();
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }

    private TextView row(String text, float size) {
        final TextView view = new TextView(getContext());
        view.setText(text);
        view.setTextColor(0xffe8eaf0);
        view.setTextSize(size);
        view.setMinHeight(dp(48));
        view.setGravity(Gravity.CENTER_VERTICAL);
        view.setPadding(dp(16), dp(6), dp(12), dp(6));
        view.setMaxLines(2);
        view.setEllipsize(TextUtils.TruncateAt.END);
        return view;
    }

    private String title(int index) {
        final String value = NativeBridge.childResourceTitle(session, index);
        return value == null || value.isEmpty() ? "Resource " + index : value;
    }

    private final class FileRow extends LinearLayout {
        final ImageView image = new ImageView(FilesDrawer.this.getContext());
        final TextView caption = new TextView(FilesDrawer.this.getContext());

        FileRow() {
            super(FilesDrawer.this.getContext());
            setOrientation(HORIZONTAL);
            setGravity(Gravity.CENTER_VERTICAL);
            setPadding(dp(12), dp(4), dp(12), dp(4));
            image.setScaleType(ImageView.ScaleType.FIT_CENTER);
            image.setBackgroundColor(0xff101014);
            addView(image, new LinearLayout.LayoutParams(dp(48), dp(48)));
            caption.setTextColor(0xffe8eaf0);
            caption.setTextSize(13f);
            caption.setMaxLines(2);
            caption.setEllipsize(TextUtils.TruncateAt.MIDDLE);
            caption.setPadding(dp(12), 0, 0, 0);
            addView(caption, new LinearLayout.LayoutParams(0, LayoutParams.WRAP_CONTENT, 1f));
        }
    }

    private final class Files extends BaseAdapter {
        @Override public int getCount() {
            return session == 0 ? 0 : Math.max(0, NativeBridge.childResourceCount(session));
        }
        @Override public Object getItem(int index) { return index; }
        @Override public long getItemId(int index) { return index; }

        @Override public View getView(int index, View recycled, ViewGroup parent) {
            final FileRow row = recycled instanceof FileRow ? (FileRow) recycled : new FileRow();
            final Drawable before = row.image.getDrawable();
            row.image.setImageDrawable(null);
            if (before instanceof BitmapDrawable) {
                final Bitmap old = ((BitmapDrawable) before).getBitmap();
                if (old != null && !old.isRecycled()) old.recycle();
            }
            row.setBackgroundColor(index == selected ? 0xff2c3f5e : Color.TRANSPARENT);
            row.caption.setText(title(index));
            final Bitmap preview = ChildResourceBrowserView.preview(session, index);
            if (preview != null) row.image.setImageBitmap(preview);
            return row;
        }
    }
}
