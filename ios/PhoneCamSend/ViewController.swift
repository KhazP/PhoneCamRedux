import UIKit
import SwiftUI

public class ViewController: UIViewController {
    private var hostingController: UIHostingController<ContentView>?

    public override func viewDidLoad() {
        super.viewDidLoad()

        let contentView = ContentView()
        let hosting = UIHostingController(rootView: contentView)
        addChild(hosting)
        view.addSubview(hosting.view)
        hosting.view.frame = view.bounds
        hosting.view.autoresizingMask = [.flexibleWidth, .flexibleHeight]
        hosting.didMove(toParent: self)
        self.hostingController = hosting
    }
}
