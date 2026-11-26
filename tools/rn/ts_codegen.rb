# ===========================================================================
# ts-codegen for iOS (CocoaPods).
#
# With autolinking (the default), ts-codegen.podspec loads this file at
# pod install and calls TsCodegen.install_post_install_hook!: after the
# Podfile's own post_install, the app's TurboModule files are added to every
# app target. The Podfile needs no ts-codegen lines.
#
# What configuring a target does:
#   - adds the app's modules (native/modules), the generated module
#     registration (native/generated/modules/*.cpp) and the generated Swift
#     to the target, under a "TsCodegen" group
#   - puts the generated headers on the header search path
#   - adds a build phase that regenerates on every build and fails with
#     "run pod install" when a spec changed since the last pod install
#     (React Native's iOS codegen only reads specs then)
#
# The manual setup of earlier versions still works (ts_codegen_generate! and
# ts_codegen_configure! below), but isn't needed with autolinking.
# ===========================================================================
require 'json'
require 'pathname'

module TsCodegen
  TOOLS = __dir__
  PHASE_NAME = '[TsCodegen] Generate models and specs'

  def self.generate(app_root, *flags)
    system('node', File.join(TOOLS, 'generate.js'), File.expand_path(app_root), *flags)
  end

  # Adds the app's TurboModule files, header paths and the generate build phase
  # to `target` of `project` (an open Xcodeproj project; the caller saves it).
  def self.configure_target!(app_root, project, target)
    app_root = File.expand_path(app_root)
    ios_dir = File.dirname(project.path.to_s)
    config = (JSON.parse(File.read(File.join(app_root, 'package.json')))['tsCodegen'] || {})
    native = config['native'] || 'native/generated'
    native_root = File.dirname(native)
    swift_out = (config['swift'] || {})['out'] || 'native/generated/swift'
    wanted = Dir[File.join(app_root, native_root, 'modules', '*.{cpp,mm,h,swift}')] +
             Dir[File.join(app_root, native, 'modules', '*.cpp')]
    wanted += Dir[File.join(app_root, swift_out, '*.swift')] if config['swift']
    wanted = wanted.map { |p| Pathname.new(p).relative_path_from(Pathname.new(ios_dir)).to_s }.sort

    group = project.main_group['TsCodegen'] || project.main_group.new_group('TsCodegen')
    group.files.each do |ref|
      next if wanted.include?(ref.path)
      target.source_build_phase.remove_file_reference(ref)
      ref.remove_from_project
    end
    wanted.each do |path|
      next if group.files.any? { |f| f.path == path }
      ref = group.new_reference(path, :group)
      ref.source_tree = 'SOURCE_ROOT'
      target.source_build_phase.add_file_reference(ref) unless path.end_with?('.h')
    end

    from_srcroot = ->(rel) { File.join('$(SRCROOT)', Pathname.new(File.join(app_root, rel)).relative_path_from(Pathname.new(ios_dir)).to_s) }
    search_paths = [
      from_srcroot.call(File.join(native_root, 'modules')),
      from_srcroot.call(native),
      from_srcroot.call(File.join(native, 'models')),
      from_srcroot.call(File.join(native, 'modules')),
      from_srcroot.call(File.join(native_root, 'third_party')),
    ]
    target.build_configurations.each do |c|
      paths = Array(c.build_settings['HEADER_SEARCH_PATHS'] || ['$(inherited)'])
      c.build_settings['HEADER_SEARCH_PATHS'] = (paths + search_paths).uniq
    end

    phase = target.shell_script_build_phases.find { |p| p.name == PHASE_NAME } ||
            target.new_shell_script_build_phase(PHASE_NAME)
    # The project file is committed, so the script holds no machine-specific
    # path: node finds the installed ts-codegen package; failing that, the
    # tools are found relative to ios/ (where they were when pod install ran).
    fallback = Pathname.new(File.join(TOOLS, 'generate.js')).relative_path_from(Pathname.new(ios_dir)).to_s
    app_from_srcroot = Pathname.new(app_root).relative_path_from(Pathname.new(ios_dir)).to_s
    phase.shell_script = <<~SH
      set -e
      if [[ -f "$PODS_ROOT/../.xcode.env" ]]; then source "$PODS_ROOT/../.xcode.env"; fi
      if [[ -f "$PODS_ROOT/../.xcode.env.local" ]]; then source "$PODS_ROOT/../.xcode.env.local"; fi
      export PATH="$PATH:/opt/homebrew/bin:/usr/local/bin"
      NODE="${NODE_BINARY:-node}"
      APP="$SRCROOT/#{app_from_srcroot}"
      GENERATE="$("$NODE" -p "try { require.resolve('ts-codegen/tools/rn/generate.js', {paths: [process.argv[1]]}) } catch (e) { '' }" "$APP")"
      if [[ -z "$GENERATE" ]]; then GENERATE="$SRCROOT/#{fallback}"; fi
      "$NODE" "$GENERATE" "$APP"
      "$NODE" "$GENERATE" "$APP" --check-pod-install
    SH
    phase.always_out_of_date = '1'
    target.build_phases.delete(phase)
    target.build_phases.insert(target.build_phases.index(target.source_build_phase), phase)
  end

  # Records the specs this pod install's React Native codegen saw, so the
  # build phase can tell when pod install is due again.
  def self.stamp_pod_install!(app_root)
    generate(app_root, '--pod-install-stamp')
  end

  # Autolinking: configure every app target after the Podfile's own
  # post_install (CocoaPods only runs plugin hooks for plugins the Podfile
  # lists, so this wraps the Podfile hook step instead).
  module InstallerHook
    def run_podfile_post_install_hooks
      super
      TsCodegen.configure_app_targets!(self)
    end
  end

  def self.install_post_install_hook!
    return if Pod::Installer.ancestors.include?(InstallerHook)
    Pod::Installer.prepend(InstallerHook)
  end

  def self.configure_app_targets!(installer)
    app_root = File.expand_path('..', Pod::Config.instance.installation_root.to_s)
    unless File.exist?(File.join(app_root, 'package.json'))
      Pod::UI.warn "ts-codegen: no package.json in #{app_root}; app targets not configured"
      return
    end
    projects = {}
    installer.aggregate_targets.each do |aggregate|
      aggregate.user_targets.each do |target|
        next unless target.respond_to?(:product_type) && target.product_type == 'com.apple.product-type.application'
        configure_target!(app_root, aggregate.user_project, target)
        projects[aggregate.user_project.path.to_s] = aggregate.user_project
        Pod::UI.puts "ts-codegen: configured target #{target.name}"
      end
    end
    # CocoaPods saves the user project after this only if it changed something
    # itself, so save it here
    projects.each_value(&:save)
    stamp_pod_install!(app_root)
  end
end

# --- the manual setup of earlier versions (not needed with autolinking) ------

def ts_codegen_generate!(app_root)
  raise 'ts-codegen: code generation failed' unless TsCodegen.generate(app_root)
end

def ts_codegen_configure!(app_root, target_name)
  require 'xcodeproj'
  ios_dir = File.join(File.expand_path(app_root), 'ios')
  project = Xcodeproj::Project.open(Dir[File.join(ios_dir, '*.xcodeproj')].first)
  target = project.targets.find { |t| t.name == target_name } or raise "ts-codegen: no target #{target_name}"
  TsCodegen.configure_target!(app_root, project, target)
  project.save
  TsCodegen.stamp_pod_install!(app_root)
end
