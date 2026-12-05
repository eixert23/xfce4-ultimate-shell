# Translations. Make sure the gettext binaries are on the distro images (CI, deb build).
#
# i18n.gettext() only warns when msgfmt is missing and silently drops the translation
# targets, so the build succeeds with an English-only plugin. Fail loudly instead.
find_program('msgfmt', required: true)

i18n = import('i18n')
i18n.gettext(gettext_package,
  preset: 'glib',
  args: ['--from-code=UTF-8', '--add-comments=TRANSLATORS:']
)
